import { DocGpu, type GpuEngine } from '../gpu/engine.ts'
import { perf } from './perf.ts'
import { call, newId } from './rpc.ts'
import { BLEND_INDEX, type EditOperation, type HistoryEntry, type LayerNode, type Receipt, type Rect, type Snapshot } from './types.ts'

export interface Thumb {
  readonly width: number
  readonly height: number
  readonly data: Uint8ClampedArray
  readonly generation: number
}

export interface CommitOptions {
  readonly bin?: Uint8Array
  readonly origin?: 'human' | 'agent'
  readonly onApply?: () => void
  readonly localLayer?: string
  readonly verify?: boolean
}

export interface View {
  zoom: number
  panX: number
  panY: number
}

const CHUNK = 1024
const PARALLEL = 6
const MASK_BYTES = 8 * 1024 * 1024

export interface SelectionMask {
  readonly rect: Rect
  readonly bytes: Uint8Array
  readonly generation: number
}

export class DocumentSession {
  readonly id: string
  gpu: DocGpu
  snapshot: Snapshot
  activeLayerId: string
  mask: SelectionMask | null = null
  history: HistoryEntry[] = []
  historyCursor = 0
  readonly thumbs = new Map<string, Thumb>()
  view: View = { zoom: 1, panX: 0, panY: 0 }
  fitted = false
  #queue: Promise<unknown> = Promise.resolve()
  readonly #local = new Map<string, number>()
  #listeners = new Set<() => void>()
  #thumbTimer: ReturnType<typeof setTimeout> | null = null
  #thumbWanted = new Set<string>()
  version = 0

  private constructor(engine: GpuEngine, snapshot: Snapshot) {
    this.id = snapshot.document_id
    this.snapshot = snapshot
    this.gpu = new DocGpu(engine, snapshot.width, snapshot.height)
    this.activeLayerId = snapshot.nodes[snapshot.nodes.length - 1]?.id ?? ''
  }

  static async create(engine: GpuEngine, name: string, width: number, height: number, background: 'white' | 'transparent'): Promise<DocumentSession> {
    const reply = await call<Snapshot>('document.create', { name, width, height, background }, { idempotencyKey: newId('create') })
    const session = new DocumentSession(engine, reply.result)
    await session.#loadAll()
    return session
  }

  static async openPng(engine: GpuEngine, name: string, png: Uint8Array): Promise<DocumentSession> {
    const reply = await call<Snapshot>('document.open_png', { name }, { bin: png, idempotencyKey: newId('open') })
    const session = new DocumentSession(engine, reply.result)
    await session.#loadAll()
    return session
  }

  get layers(): readonly LayerNode[] {
    return this.snapshot.nodes
  }

  get selection(): Rect | null {
    const s = this.snapshot.selection
    return s && s.bounds.w > 0 && s.bounds.h > 0 ? s.bounds : null
  }

  selected(x: number, y: number): boolean {
    const m = this.mask
    if (!m) return false
    const px = Math.floor(x) - m.rect.x
    const py = Math.floor(y) - m.rect.y
    if (px < 0 || py < 0 || px >= m.rect.w || py >= m.rect.h) return false
    return m.bytes[py * m.rect.w + px]! >= 128
  }

  async #readMask(snapshot: Snapshot): Promise<SelectionMask | null | undefined> {
    const s = snapshot.selection
    const generation = s?.generation ?? -1
    if (this.mask ? this.mask.generation === generation : !s) return undefined
    if (!s || s.bounds.w <= 0 || s.bounds.h <= 0) return null
    const b = s.bounds
    const bytes = new Uint8Array(b.w * b.h)
    const rows = Math.max(1, Math.floor(MASK_BYTES / b.w))
    const jobs: Array<() => Promise<void>> = []
    for (let y = b.y; y < b.y + b.h; y += rows) {
      const part = { x: b.x, y, w: b.w, h: Math.min(rows, b.y + b.h - y) }
      jobs.push(async () => {
        const reply = await call<{ rect: Rect }>('selection.read', { document_id: this.id, rect: part })
        const got = reply.result.rect
        for (let r = 0; r < got.h; r++) bytes.set(reply.bin.subarray(r * got.w, (r + 1) * got.w), (got.y - b.y + r) * b.w + (got.x - b.x))
      })
    }
    await runLimited(jobs, PARALLEL)
    return { rect: { ...b }, bytes, generation }
  }

  #setMask(mask: SelectionMask | null | undefined): void {
    if (mask === undefined) return
    this.mask = mask
    this.gpu.setSelection(mask ? mask.rect : null, mask?.bytes)
  }

  get activeLayer(): LayerNode | undefined {
    return this.snapshot.nodes.find((n) => n.id === this.activeLayerId)
  }

  subscribe(listener: () => void): () => void {
    this.#listeners.add(listener)
    return () => this.#listeners.delete(listener)
  }

  changed(): void {
    this.version++
    for (const listener of this.#listeners) listener()
  }

  setActive(id: string): void {
    this.activeLayerId = id
    this.#pushLayers()
    this.changed()
  }

  async #loadAll(): Promise<void> {
    const t0 = performance.now()
    this.#pushLayers()
    const jobs: Array<() => Promise<void>> = []
    for (const node of this.snapshot.nodes) {
      this.gpu.slotOf(node.id)
      if (node.bounds.w > 0 && node.bounds.h > 0) jobs.push(...this.#regionJobs(node.id, node.bounds))
    }
    await runLimited(jobs, PARALLEL)
    this.mask = null
    this.#setMask(await this.#readMask(this.snapshot))
    perf.span('doc', 'load', performance.now() - t0, { width: this.snapshot.width, height: this.snapshot.height, layers: this.snapshot.nodes.length })
    await this.refreshHistory()
    this.#requestThumbs(this.snapshot.nodes.map((n) => n.id))
  }

  #regionJobs(layerId: string, rect: Rect): Array<() => Promise<void>> {
    return this.#fetchJobs(layerId, rect, (got, rgba) => this.gpu.upload(layerId, got, rgba))
  }

  #fetchJobs(layerId: string, rect: Rect, sink: (rect: Rect, rgba: Uint8Array) => void): Array<() => Promise<void>> {
    const jobs: Array<() => Promise<void>> = []
    for (let y = rect.y; y < rect.y + rect.h; y += CHUNK) {
      for (let x = rect.x; x < rect.x + rect.w; x += CHUNK) {
        const part = { x, y, w: Math.min(CHUNK, rect.x + rect.w - x), h: Math.min(CHUNK, rect.y + rect.h - y) }
        jobs.push(async () => {
          const reply = await call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: layerId, rect: part })
          const got = reply.result.rect
          if (got.w > 0 && got.h > 0) sink(got, reply.bin)
        })
      }
    }
    return jobs
  }

  #pushLayers(): void {
    this.gpu.setLayers(
      this.snapshot.nodes.map((n) => ({ id: n.id, visible: n.visible, opacity: n.opacity, mode: BLEND_INDEX[n.blend_mode] ?? 0 })),
      this.activeLayerId,
    )
  }

  commit(label: string, operations: EditOperation[], options: CommitOptions = {}): Promise<Receipt> {
    if (options.localLayer) this.#local.set(options.localLayer, (this.#local.get(options.localLayer) ?? 0) + 1)
    const run = async () => {
      const t0 = performance.now()
      const transaction = {
        schema_version: '1.0',
        transaction_id: newId('tx'),
        document_id: this.id,
        expected_revision: this.snapshot.revision,
        origin: options.origin ?? 'human',
        label,
        policy: { principal: 'user', scopes: ['document:write'], approved: true },
        operations,
      }
      const reply = await call<Receipt>(
        'edit.commit',
        { document_id: this.id, transaction },
        { bin: options.bin, idempotencyKey: transaction.transaction_id, traceId: transaction.transaction_id },
      )
      await this.#apply(reply.result, options)
      perf.span('edit', label, performance.now() - t0, { workerMs: reply.workerMs, rpcMs: reply.totalMs })
      return reply.result
    }
    const next = this.#queue.then(run, run)
    this.#queue = next.catch(() => undefined)
    return next
  }

  undo(): Promise<Receipt | null> {
    return this.#step('edit.undo')
  }

  redo(): Promise<Receipt | null> {
    return this.#step('edit.redo')
  }

  #step(method: 'edit.undo' | 'edit.redo'): Promise<Receipt | null> {
    const run = async () => {
      if (method === 'edit.undo' && this.historyCursor <= 0) return null
      if (method === 'edit.redo' && this.historyCursor >= this.history.length) return null
      const reply = await call<Receipt>(method, { document_id: this.id, expected_revision: this.snapshot.revision }, { idempotencyKey: newId(method) })
      await this.#apply(reply.result)
      return reply.result
    }
    const next = this.#queue.then(run, run)
    this.#queue = next.catch(() => undefined)
    return next
  }

  async #apply(receipt: Receipt, options: CommitOptions = {}): Promise<void> {
    const t0 = performance.now()
    if (receipt.snapshot.width !== this.snapshot.width || receipt.snapshot.height !== this.snapshot.height) return this.#reshape(receipt)
    const local = options.localLayer
    const newer = local ? (this.#local.get(local) ?? 0) > 1 : false
    const now = new Set(receipt.snapshot.nodes.map((n) => n.id))
    const fetched: Array<{ layer: string; rect: Rect; rgba: Uint8Array }> = []
    const jobs: Array<() => Promise<void>> = []
    for (const r of receipt.affected.rects) {
      if (!now.has(r.layer_id) || r.w <= 0 || r.h <= 0) continue
      if (newer && r.layer_id === local) continue
      jobs.push(...this.#fetchJobs(r.layer_id, r, (rect, rgba) => fetched.push({ layer: r.layer_id, rect, rgba })))
    }
    const maskJob = this.#readMask(receipt.snapshot)
    await runLimited(jobs, PARALLEL)
    const mask = await maskJob
    const tFetched = performance.now()
    if (options.verify && local && !newer) await this.#verify(local, fetched.filter((f) => f.layer === local))
    const before = new Set(this.snapshot.nodes.map((n) => n.id))
    this.snapshot = receipt.snapshot
    for (const id of before) if (!now.has(id)) this.gpu.release(id)
    if (!now.has(this.activeLayerId)) this.activeLayerId = this.snapshot.nodes[this.snapshot.nodes.length - 1]?.id ?? ''
    if (receipt.affected.created.length > 0) this.activeLayerId = receipt.affected.created[receipt.affected.created.length - 1]!
    options.onApply?.()
    this.#setMask(mask)
    for (const id of receipt.affected.created) this.gpu.clearLayer(id)
    for (const f of fetched) this.gpu.upload(f.layer, f.rect, f.rgba)
    this.#pushLayers()
    if (local) this.#local.set(local, Math.max(0, (this.#local.get(local) ?? 1) - 1))
    perf.span('sync', 'receipt', performance.now() - t0, { fetchMs: tFetched - t0, bytes: fetched.reduce((n, f) => n + f.rgba.byteLength, 0), skipped: newer })
    await this.refreshHistory()
    this.#requestThumbs([...new Set([...receipt.affected.objects, ...receipt.affected.created])])
    this.changed()
  }

  async #verify(layer: string, regions: ReadonlyArray<{ rect: Rect; rgba: Uint8Array }>): Promise<void> {
    let maxDiff = 0
    let over1 = 0
    let pixels = 0
    for (const { rect, rgba } of regions) {
      const gpu = await this.gpu.readPixels({ layer }, rect)
      pixels += rect.w * rect.h
      for (let i = 0; i < rgba.length; i++) {
        const d = Math.abs(rgba[i]! - gpu[i]!)
        if (d > maxDiff) maxDiff = d
        if (d > 1) over1++
      }
    }
    perf.sample('golden:maxdiff', maxDiff)
    console.log(`[golden] ${JSON.stringify({ layer, pixels, maxDiff, over1 })}`)
  }

  async #reshape(receipt: Receipt): Promise<void> {
    const t0 = performance.now()
    const old = this.gpu
    this.snapshot = receipt.snapshot
    this.gpu = new DocGpu(old.engine, this.snapshot.width, this.snapshot.height)
    if (!this.snapshot.nodes.some((n) => n.id === this.activeLayerId)) this.activeLayerId = this.snapshot.nodes[this.snapshot.nodes.length - 1]?.id ?? ''
    await this.#loadAll()
    old.destroy()
    this.fitted = false
    perf.span('sync', 'reshape', performance.now() - t0, { width: this.snapshot.width, height: this.snapshot.height })
    this.changed()
  }

  async refreshHistory(): Promise<void> {
    const reply = await call<{ entries: HistoryEntry[]; cursor: number }>('history.list', { document_id: this.id })
    this.history = reply.result.entries
    this.historyCursor = reply.result.cursor
    this.changed()
  }

  #requestThumbs(ids: readonly string[]): void {
    for (const id of ids) this.#thumbWanted.add(id)
    if (this.#thumbTimer) return
    this.#thumbTimer = setTimeout(() => {
      this.#thumbTimer = null
      const wanted = [...this.#thumbWanted]
      this.#thumbWanted.clear()
      void Promise.all(wanted.map((id) => this.#thumb(id))).then(() => this.changed())
    }, 120)
  }

  async #thumb(id: string): Promise<void> {
    const node = this.snapshot.nodes.find((n) => n.id === id)
    if (!node) return
    try {
      const reply = await call<{ width: number; height: number }>('layer.thumbnail', { document_id: this.id, layer_id: id, max: 64 })
      this.thumbs.set(id, { width: reply.result.width, height: reply.result.height, data: new Uint8ClampedArray(reply.bin), generation: node.generation })
    } catch (error) {
      console.log(`[editor] thumbnail ${id}: ${String(error)}`)
    }
  }

  async reloadLayers(): Promise<{ ms: number; bytes: number }> {
    const t0 = performance.now()
    let bytes = 0
    const jobs: Array<() => Promise<void>> = []
    for (const node of this.snapshot.nodes) {
      if (node.bounds.w <= 0 || node.bounds.h <= 0) continue
      jobs.push(
        ...this.#fetchJobs(node.id, node.bounds, (rect, rgba) => {
          bytes += rgba.byteLength
          this.gpu.upload(node.id, rect, rgba)
        }),
      )
    }
    await runLimited(jobs, PARALLEL)
    return { ms: performance.now() - t0, bytes }
  }

  async exportPng(): Promise<Uint8Array> {
    const reply = await call<{ width: number; height: number }>('document.export_png', { document_id: this.id })
    return reply.bin
  }

  close(): void {
    void call('document.close', { document_id: this.id }).catch(() => undefined)
    this.gpu.destroy()
  }
}

async function runLimited(jobs: readonly (() => Promise<void>)[], limit: number): Promise<void> {
  let next = 0
  const lanes = Array.from({ length: Math.min(limit, jobs.length) }, async () => {
    while (next < jobs.length) {
      const job = jobs[next++]!
      await job()
    }
  })
  await Promise.all(lanes)
}
