import type { DisplayBackend, DisplayFactory } from './display.ts'
import type { AssetRef } from './assets.ts'
import { perf } from './perf.ts'
import { call, newId } from './rpc.ts'
import type { EditOp } from './ops.ts'
import { displayProgram, effectId, effectLayers, isAdjustment, isGroup, ownsPixels, parseEffectId, QUICK_MASK_LAYER } from './layerTree.ts'
import { type Adjustment, type ChannelInfo, type CompatReport, type ExportFormat, type HistoryEntry, type LayerNode, type Receipt, type Rect, type Snapshot } from './types.ts'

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
  readonly localMask?: boolean
  // replace the previous history step when it has the same label (dialog previews)
  readonly amend?: boolean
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

class GoldenDiff {
  maxDiff = 0
  over1 = 0
  pixels = 0
  worst: { x: number; y: number; worker: number[]; gpu: number[] } | null = null

  add(worker: Uint8Array, gpu: Uint8Array, rect: Rect, bpp = 4): void {
    this.pixels += rect.w * rect.h
    for (let i = 0; i < worker.length; i++) {
      const d = Math.abs(worker[i]! - gpu[i]!)
      if (d > 1) this.over1++
      if (d <= this.maxDiff) continue
      this.maxDiff = d
      const p = Math.floor(i / bpp)
      const at = p * bpp
      const x = rect.x + (p % rect.w)
      const y = rect.y + Math.floor(p / rect.w)
      this.worst = { x, y, worker: [...worker.subarray(at, at + bpp)], gpu: [...gpu.subarray(at, at + bpp)] }
    }
  }

  report(fields: Record<string, string>): void {
    perf.sample('golden:maxdiff', this.maxDiff)
    console.log(`[golden] ${JSON.stringify({ ...fields, pixels: this.pixels, maxDiff: this.maxDiff, over1: this.over1, worst: this.worst })}`)
  }
}

export class DocumentSession {
  readonly id: string
  display: DisplayBackend
  readonly #factory: DisplayFactory
  snapshot: Snapshot
  activeLayerId: string
  mask: SelectionMask | null = null
  history: HistoryEntry[] = []
  historyCursor = 0
  // History Brush source: a History step (0 = the snapshot), Photoshop's left column
  historySource = 0
  #historyPseudo: string | null = null
  readonly thumbs = new Map<string, Thumb>()
  readonly maskThumbs = new Map<string, Thumb>()
  maskTarget = false
  readonly #layerMaskGen = new Map<string, number>()
  view: View = { zoom: 1, panX: 0, panY: 0 }
  fitted = false
  #queue: Promise<unknown> = Promise.resolve()
  readonly #local = new Map<string, number>()
  #listeners = new Set<() => void>()
  #thumbTimer: ReturnType<typeof setTimeout> | null = null
  #thumbWanted = new Set<string>()
  version = 0

  private constructor(factory: DisplayFactory, snapshot: Snapshot) {
    this.id = snapshot.document_id
    this.snapshot = snapshot
    this.#factory = factory
    this.display = this.#createDisplay()
    this.#attachLoader()
    this.activeLayerId = snapshot.nodes[snapshot.nodes.length - 1]?.id ?? ''
  }

  onRedraw: () => void = () => {}

  #createDisplay(): DisplayBackend {
    return this.#factory(this.snapshot.width, this.snapshot.height, async (rect, level) => {
      const reply = await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect, level })
      const got = reply.result.rect
      return got.w === rect.w && got.h === rect.h ? reply.bin : null
    })
  }

  #attachLoader(): void {
    this.display.setLoader(
      async (layerId, kind, level, rect) => {
        const reply =
          kind !== 'mask'
            ? await this.#readPixels(layerId, rect, level)
            : layerId === QUICK_MASK_LAYER
              ? await call<{ rect: Rect }>('channel.read', { document_id: this.id, channel_id: 'Q', rect, level })
              : await call<{ rect: Rect }>('mask.read', { document_id: this.id, layer_id: layerId, rect, level })
        const got = reply.result.rect
        return got.w === rect.w && got.h === rect.h ? reply.bin : null
      },
      () => this.onRedraw(),
    )
  }

  // The History Brush's source as a display pseudo-layer `<layer>@<step>@<entry>`: the
  // layer at that History step (the entry id keeps a later, different step apart).
  historySourceId(layerId: string): { id: string; step: number } {
    if (this.historySource > this.historyCursor) this.historySource = 0
    const step = this.historySource
    const id = `${layerId}@${step}@${step === 0 ? 'snapshot' : this.history[step - 1]!.transaction_id}`
    if (this.#historyPseudo !== id) {
      if (this.#historyPseudo) this.display.release(this.#historyPseudo)
      // A new slot reads as empty until its pages are marked missing (then loaded on demand).
      this.display.invalidate(id, this.#fullCanvas(), this.#fullCanvas())
    }
    this.#historyPseudo = id
    return { id, step }
  }

  // layer.read for a layer, an effect pseudo-layer (`<id>::shadow`, `<id>::stroke`) or
  // a History Brush source (`<id>@<step>@…`).
  #readPixels(id: string, rect: Rect, level: number) {
    const at = id.indexOf('@')
    if (at > 0) return call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: id.slice(0, at), step: Number(id.split('@')[1]), rect, level })
    const fx = parseEffectId(id)
    return call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: fx ? fx.layer : id, rect, level, ...(fx ? { channel: fx.channel } : {}) })
  }

  // Effect pseudo-layers shown last time, so the ones that go away give back their slot.
  #effects = new Set<string>()

  #invalidateEffects(): void {
    for (const e of effectLayers(this.snapshot.nodes, this.snapshot.width, this.snapshot.height)) this.display.invalidate(e.id, this.#fullCanvas(), e.bounds)
  }

  #fullCanvas(): Rect {
    return { x: 0, y: 0, w: this.snapshot.width, h: this.snapshot.height }
  }

  static async create(factory: DisplayFactory, name: string, width: number, height: number, background: 'white' | 'transparent'): Promise<DocumentSession> {
    const reply = await call<Snapshot>('document.create', { name, width, height, background }, { idempotencyKey: newId('create') })
    const session = new DocumentSession(factory, reply.result)
    await session.#loadAll()
    return session
  }

  // Image > Duplicate: the worker copies the document (protocol §4); this session shows it.
  static async duplicate(factory: DisplayFactory, source: DocumentSession, name: string): Promise<DocumentSession> {
    const reply = await call<Snapshot>('document.duplicate', { document_id: source.id, name }, { idempotencyKey: newId('duplicate') })
    const session = new DocumentSession(factory, reply.result)
    await session.#loadAll()
    return session
  }

  static async fromSnapshot(factory: DisplayFactory, snapshot: Snapshot): Promise<DocumentSession> {
    const session = new DocumentSession(factory, snapshot)
    await session.#loadAll()
    return session
  }

  static async openAsset(factory: DisplayFactory, name: string, asset: AssetRef): Promise<{ session: DocumentSession; report: CompatReport | null }> {
    const payload = { name, asset_id: asset.asset_id }
    const reply = await call<Snapshot & { import_report?: CompatReport }>('document.open', payload, { idempotencyKey: newId('open') })
    const session = new DocumentSession(factory, reply.result)
    await session.#loadAll()
    return { session, report: reply.result.import_report ?? null }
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
    this.display.setSelection(mask ? mask.rect : null, mask?.bytes)
  }

  // Layers that own pixels; groups only shape the composite program.
  // Layers with a display slot: pixel layers, and adjustment layers for their mask.
  get #slotNodes(): LayerNode[] {
    return this.snapshot.nodes.filter((n) => !isGroup(n))
  }

  // Adjustment parameters shown while the Properties panel edits them, before the
  // adjustment.update commit lands.
  readonly #adjusting = new Map<string, Adjustment>()

  previewAdjustment(id: string, adj: Adjustment | null): void {
    if (adj) this.#adjusting.set(id, adj)
    else this.#adjusting.delete(id)
    this.#pushLayers()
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

  setActive(id: string, mask = false): void {
    const node = this.snapshot.nodes.find((n) => n.id === id)
    // An adjustment layer has no pixels, so like Photoshop it always targets its mask.
    this.maskTarget = (mask || (!!node && isAdjustment(node))) && !!node?.mask
    this.activeLayerId = id
    this.selectedIds = new Set([id])
    this.#pushLayers()
    this.changed()
  }

  // Layers selected in the Layers panel (Shift / Cmd-click); always holds the active one.
  selectedIds: ReadonlySet<string> = new Set()

  selectLayers(ids: readonly string[], active: string): void {
    this.setActive(active)
    this.selectedIds = new Set([...ids, active])
    this.changed()
  }

  // The selected layers that move as units, top of the stack first: a layer inside a
  // selected group is left out (it goes with the group).
  get selectedTop(): string[] {
    const nodes = this.snapshot.nodes
    const chosen = nodes.filter((n) => this.selectedIds.has(n.id) || n.id === this.activeLayerId)
    const ids = new Set(chosen.map((n) => n.id))
    const byId = new Map(nodes.map((n) => [n.id, n] as const))
    const nested = (n: LayerNode) => {
      for (let p = n.parent_id, guard = 0; p && guard <= nodes.length; guard++, p = byId.get(p)?.parent_id ?? null) if (ids.has(p)) return true
      return false
    }
    return chosen.filter((n) => !nested(n)).map((n) => n.id).reverse()
  }

  async #loadAll(): Promise<void> {
    const t0 = performance.now()
    this.#pushLayers()
    for (const node of this.#slotNodes) this.display.invalidate(node.id, this.#fullCanvas(), node.bounds.w > 0 && node.bounds.h > 0 ? node.bounds : null)
    this.#invalidateEffects()
    await this.display.warm(this.#slotNodes.map((n) => n.id))
    this.mask = null
    this.#setMask(await this.#readMask(this.snapshot))
    this.#layerMaskGen.clear()
    this.#setLayerMasks(await this.#readLayerMasks(this.snapshot, [], null))
    perf.span('doc', 'load', performance.now() - t0, { width: this.snapshot.width, height: this.snapshot.height, layers: this.snapshot.nodes.length })
    await this.refreshHistory()
    this.#requestThumbs(this.snapshot.nodes.filter((n) => !isGroup(n) || n.mask).map((n) => n.id))
  }

  #pushLayers(): void {
    const program = displayProgram(this.snapshot.nodes, this.#adjusting)
    const effects = new Set(program.filter((m) => parseEffectId(m.id)).map((m) => m.id))
    for (const id of this.#effects) if (!effects.has(id)) this.display.release(id)
    this.#effects = effects
    const quick = this.quickMask
    if (quick) program.push({ id: QUICK_MASK_LAYER, visible: true, opacity: 0.5, mode: 0, mask: 1, maskValue: quick.default, op: 'quickmask' })
    else if (this.#quickShown) this.display.release(QUICK_MASK_LAYER)
    this.#quickShown = !!quick
    this.display.setLayers(program, quick ? QUICK_MASK_LAYER : this.activeLayerId)
  }

  #quickShown = false

  get channels(): readonly ChannelInfo[] {
    return this.snapshot.channels ?? []
  }

  // Quick Mask mode: the channel exists while it lasts (protocol §5.15).
  get quickMask(): ChannelInfo | null {
    return this.channels.find((c) => c.quick_mask) ?? null
  }

  // The alpha channel paint ops target instead of the layer (only the Quick Mask for now).
  get channelTarget(): string | null {
    return this.quickMask?.id ?? null
  }

  get canReselect(): boolean {
    return !!this.snapshot.can_reselect && !this.quickMask
  }

  readonly channelThumbs = new Map<string, Thumb>()
  // The composite's red, green and blue as grey thumbnails, then RGB itself.
  colorThumbs: { rgb: Thumb; r: Thumb; g: Thumb; b: Thumb } | null = null
  #channelsTimer: ReturnType<typeof setTimeout> | null = null

  // Channels panel thumbnails: the composite and each alpha channel, read at a coarse
  // level and boxed down to 64 px.
  requestChannelThumbs(): void {
    if (this.#channelsTimer) return
    this.#channelsTimer = setTimeout(() => {
      this.#channelsTimer = null
      void this.#channelThumbs().then(() => this.changed())
    }, 200)
  }

  async #channelThumbs(): Promise<void> {
    const { width, height } = this.snapshot
    let level = 0
    while (level < 4 && Math.max(width, height) >> level > 256) level++
    const rect = { x: 0, y: 0, w: Math.ceil(width / 2 ** level), h: Math.ceil(height / 2 ** level) }
    try {
      const comp = await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect, level })
      const got = comp.result.rect
      const rgba = boxThumb(comp.bin, got.w, got.h, 4, 64)
      const grey = (c: number): Thumb => {
        const out = new Uint8ClampedArray(rgba.data.length)
        for (let i = 0; i < out.length; i += 4) {
          const v = rgba.data[i + c]!
          out.set([v, v, v, 255], i)
        }
        return { ...rgba, data: out }
      }
      this.colorThumbs = { rgb: rgba, r: grey(0), g: grey(1), b: grey(2) }
      const keep = new Set<string>()
      for (const ch of this.channels) {
        keep.add(ch.id)
        if (this.channelThumbs.get(ch.id)?.generation === ch.generation) continue
        const reply = await call<{ rect: Rect }>('channel.read', { document_id: this.id, channel_id: ch.id, rect, level })
        const r = reply.result.rect
        this.channelThumbs.set(ch.id, { ...boxThumb(reply.bin, r.w, r.h, 1, 64), generation: ch.generation })
      }
      for (const id of [...this.channelThumbs.keys()]) if (!keep.has(id)) this.channelThumbs.delete(id)
    } catch (error) {
      console.log(`[editor] channel thumbnails: ${String(error)}`)
    }
  }


  commit(label: string, operations: EditOp[], options: CommitOptions = {}): Promise<Receipt> {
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
        ...(options.amend ? { amend: true } : {}),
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

  // Resolves once every queued commit, undo and redo has been applied (Actions playback
  // waits on it between steps).
  idle(): Promise<void> {
    return this.#queue.then(() => undefined)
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
    const fetched: Array<{ layer: string; level: number; rect: Rect; rgba: Uint8Array }> = []
    const refreshed: Array<{ layer: string; rect: Rect }> = []
    const jobs: Array<() => Promise<void>> = []
    const bounds = new Map(receipt.snapshot.nodes.map((n) => [n.id, n.bounds] as const))
    for (const r of receipt.affected.rects) {
      if (!now.has(r.layer_id) || r.w <= 0 || r.h <= 0 || r.channel === 'mask' || r.channel === 'fill') continue
      const effect = r.channel === 'shadow' || r.channel === 'stroke' || r.channel === 'glow' || r.channel === 'inner' || r.channel === 'inner_glow' || r.channel === 'satin' || r.channel === 'bevel_highlight' || r.channel === 'bevel_shadow' ? effectId(r.layer_id, r.channel) : null
      if (!effect && newer && r.layer_id === local) continue
      const id = effect ?? r.layer_id
      const rect = { x: r.x, y: r.y, w: r.w, h: r.h }
      refreshed.push({ layer: id, rect })
      if (effect) bounds.set(effect, rect)
      for (const item of this.display.residentRects(id, rect)) {
        jobs.push(async () => {
          const reply = await this.#readPixels(id, item.rect, item.level)
          const got = reply.result.rect
          if (got.w > 0 && got.h > 0) fetched.push({ layer: id, level: item.level, rect: got, rgba: reply.bin })
        })
      }
    }
    const maskJob = this.#readMask(receipt.snapshot)
    const layerMaskJob = this.#readLayerMasks(receipt.snapshot, receipt.affected.rects, newer && options.localMask ? (local ?? null) : null, receipt.affected.channel_rects)
    await runLimited(jobs, PARALLEL)
    const mask = await maskJob
    const layerMasks = await layerMaskJob
    const tFetched = performance.now()
    const verify = options.verify && this.display.kind === 'gpu'
    if (verify && local && !newer && !options.localMask) await this.#verify(local, fetched.filter((f) => f.layer === local && f.level === 0))
    if (verify && local && !newer && options.localMask) await this.#verifyMask(local, layerMasks.filter((m) => m.layer === local))
    const before = new Set(this.snapshot.nodes.map((n) => n.id))
    this.snapshot = receipt.snapshot
    for (const id of before) if (!now.has(id)) this.display.release(id)
    if (!now.has(this.activeLayerId)) this.activeLayerId = this.snapshot.nodes[this.snapshot.nodes.length - 1]?.id ?? ''
    if (receipt.affected.created.length > 0) this.activeLayerId = receipt.affected.created[receipt.affected.created.length - 1]!
    const kept = [...this.selectedIds].filter((id) => now.has(id) && receipt.affected.created.length === 0)
    this.selectedIds = new Set([...kept, this.activeLayerId])
    options.onApply?.()
    this.#setMask(mask)
    this.#setLayerMasks(layerMasks)
    if (this.maskTarget && !this.activeLayer?.mask) this.maskTarget = false
    if (this.activeLayer && isAdjustment(this.activeLayer) && this.activeLayer.mask) this.maskTarget = true
    const groups = new Set(this.snapshot.nodes.filter(isGroup).map((n) => n.id))
    for (const id of receipt.affected.created) if (!groups.has(id)) this.display.invalidate(id, this.#fullCanvas(), bounds.get(id) ?? null)
    for (const r of refreshed) this.display.invalidate(r.layer, r.rect, bounds.get(r.layer) ?? null)
    for (const f of fetched) this.display.uploadAt(f.layer, 'pixels', f.level, f.rect, f.rgba)
    this.#pushLayers()
    if (local) {
      const left = Math.max(0, (this.#local.get(local) ?? 1) - 1)
      this.#local.set(local, left)
      if (left === 0) this.display.unpin(local)
    }
    perf.span('sync', 'receipt', performance.now() - t0, { fetchMs: tFetched - t0, bytes: fetched.reduce((n, f) => n + f.rgba.byteLength, 0), skipped: newer })
    await this.refreshHistory()
    this.#requestThumbs([...new Set([...receipt.affected.objects, ...receipt.affected.created])])
    this.changed()
  }

  async #readLayerMasks(
    snapshot: Snapshot,
    rects: Receipt['affected']['rects'],
    skip: string | null,
    channelRects: Receipt['affected']['channel_rects'] = [],
  ): Promise<Array<{ layer: string; rect: Rect; bytes: Uint8Array | null; generation: number; value: number }>> {
    const out: Array<{ layer: string; rect: Rect; bytes: Uint8Array | null; generation: number; value: number }> = []
    const full = { x: 0, y: 0, w: snapshot.width, h: snapshot.height }
    const jobs: Array<() => Promise<void>> = []
    for (const node of snapshot.nodes) {
      const known = this.#layerMaskGen.get(node.id)
      if (!node.mask) {
        if (known !== undefined) out.push({ layer: node.id, rect: full, bytes: null, generation: -1, value: 255 })
        continue
      }
      if (known === node.mask.generation || node.id === skip) continue
      const own = rects.filter((r) => r.layer_id === node.id && r.channel === 'mask' && r.w > 0 && r.h > 0)
      const region = known !== undefined && own.length > 0 ? own.map((r) => ({ x: r.x, y: r.y, w: r.w, h: r.h })).reduce(unionRect) : firstRegion(known, node.mask.stored, full)
      const bytes = new Uint8Array(region.w * region.h)
      const rows = Math.max(1, Math.floor(MASK_BYTES / Math.max(1, region.w)))
      for (let y = region.y; y < region.y + region.h; y += rows) {
        const part = { x: region.x, y, w: region.w, h: Math.min(rows, region.y + region.h - y) }
        jobs.push(async () => {
          const reply = await call<{ rect: Rect }>('mask.read', { document_id: this.id, layer_id: node.id, rect: part })
          const got = reply.result.rect
          for (let r = 0; r < got.h; r++) bytes.set(reply.bin.subarray(r * got.w, (r + 1) * got.w), (got.y - region.y + r) * region.w + (got.x - region.x))
        })
      }
      out.push({ layer: node.id, rect: region, bytes, generation: node.mask.generation, value: node.mask.default })
    }
    // The Quick Mask channel, shown through the same mask pages as a layer mask.
    const quick = snapshot.channels?.find((c) => c.quick_mask)
    const knownQuick = this.#layerMaskGen.get(QUICK_MASK_LAYER)
    if (!quick) {
      if (knownQuick !== undefined) out.push({ layer: QUICK_MASK_LAYER, rect: full, bytes: null, generation: -1, value: 255 })
    } else if (knownQuick !== quick.generation && skip !== QUICK_MASK_LAYER) {
      const own = (channelRects ?? []).filter((r) => r.channel_id === quick.id && r.w > 0 && r.h > 0)
      const region = knownQuick !== undefined && own.length > 0 ? own.map((r) => ({ x: r.x, y: r.y, w: r.w, h: r.h })).reduce(unionRect) : firstRegion(knownQuick, quick.stored, full)
      const bytes = new Uint8Array(region.w * region.h)
      const rows = Math.max(1, Math.floor(MASK_BYTES / Math.max(1, region.w)))
      const parts: Array<() => Promise<void>> = []
      for (let y = region.y; y < region.y + region.h; y += rows) {
        const part = { x: region.x, y, w: region.w, h: Math.min(rows, region.y + region.h - y) }
        parts.push(async () => {
          const reply = await call<{ rect: Rect }>('channel.read', { document_id: this.id, channel_id: quick.id, rect: part })
          const got = reply.result.rect
          for (let r = 0; r < got.h; r++) bytes.set(reply.bin.subarray(r * got.w, (r + 1) * got.w), (got.y - region.y + r) * region.w + (got.x - region.x))
        })
      }
      jobs.push(...parts)
      out.push({ layer: QUICK_MASK_LAYER, rect: region, bytes, generation: quick.generation, value: quick.default })
    }
    await runLimited(jobs, PARALLEL)
    return out
  }

  #setLayerMasks(masks: ReadonlyArray<{ layer: string; rect: Rect; bytes: Uint8Array | null; generation: number; value: number }>): void {
    for (const m of masks) {
      if (!m.bytes) {
        this.#layerMaskGen.delete(m.layer)
        this.maskThumbs.delete(m.layer)
        continue
      }
      this.display.uploadMask(m.layer, m.rect, m.bytes, m.value)
      this.#layerMaskGen.set(m.layer, m.generation)
    }
  }

  async #verifyMask(layer: string, regions: ReadonlyArray<{ rect: Rect; bytes: Uint8Array | null }>): Promise<void> {
    const diff = new GoldenDiff()
    for (const { rect, bytes } of regions) if (bytes) diff.add(bytes, await this.display.readMask(layer, rect), rect, 1)
    diff.report({ layer, channel: 'mask' })
  }

  async #verify(layer: string, regions: ReadonlyArray<{ rect: Rect; rgba: Uint8Array }>): Promise<void> {
    const diff = new GoldenDiff()
    for (const { rect, rgba } of regions) diff.add(rgba, await this.display.readPixels({ layer }, rect), rect)
    diff.report({ layer })
  }

  // Whole-document golden: the display's composite (GPU shader, or the CPU tiles)
  // against composite.read, chunk by chunk. Groups, blend modes and masks all meet
  // here, so it catches any drift between displayProgram and composite_program.
  async verifyComposite(): Promise<number> {
    const diff = new GoldenDiff()
    const { width, height } = this.snapshot
    for (let y = 0; y < height; y += CHUNK) {
      for (let x = 0; x < width; x += CHUNK) {
        const rect = { x, y, w: Math.min(CHUNK, width - x), h: Math.min(CHUNK, height - y) }
        const reply = await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect, level: 0 })
        diff.add(reply.bin, await this.display.readPixels('composite', rect), rect)
      }
    }
    diff.report({ composite: this.display.kind, groups: String(this.snapshot.nodes.filter(isGroup).length), adjustments: String(this.snapshot.nodes.filter(isAdjustment).length) })
    return diff.maxDiff
  }

  async verifyPreview(layer: string, label: string, preview: { rect: Rect; rgba: Uint8Array }): Promise<void> {
    const reply = await call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: layer, rect: preview.rect, level: 0 })
    const got = reply.result.rect
    if (got.x !== preview.rect.x || got.y !== preview.rect.y || got.w !== preview.rect.w || got.h !== preview.rect.h) return
    const diff = new GoldenDiff()
    diff.add(reply.bin, preview.rgba, got)
    diff.report({ layer, preview: label })
  }

  async #reshape(receipt: Receipt): Promise<void> {
    const t0 = performance.now()
    const old = this.display
    this.snapshot = receipt.snapshot
    this.display = this.#createDisplay()
    this.#attachLoader()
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
    if (!node || (isGroup(node) && !node.mask)) return
    try {
      if (ownsPixels(node)) {
        const reply = await call<{ width: number; height: number }>('layer.thumbnail', { document_id: this.id, layer_id: id, max: 64 })
        this.thumbs.set(id, { width: reply.result.width, height: reply.result.height, data: new Uint8ClampedArray(reply.bin), generation: node.generation })
      }
      if (node.mask) {
        const m = await call<{ width: number; height: number }>('layer.thumbnail', { document_id: this.id, layer_id: id, max: 64, channel: 'mask' })
        const { width, height } = m.result
        let data = new Uint8ClampedArray(m.bin)
        if (data.length === width * height) {
          const rgba = new Uint8ClampedArray(width * height * 4)
          for (let i = 0; i < width * height; i++) rgba.set([data[i]!, data[i]!, data[i]!, 255], i * 4)
          data = rgba
        }
        this.maskThumbs.set(id, { width, height, data, generation: node.mask.generation })
      } else this.maskThumbs.delete(id)
    } catch (error) {
      console.log(`[editor] thumbnail ${id}: ${String(error)}`)
    }
  }

  async reloadLayers(): Promise<{ ms: number; bytes: number }> {
    const t0 = performance.now()
    for (const node of this.#slotNodes) this.display.invalidate(node.id, this.#fullCanvas(), node.bounds.w > 0 && node.bounds.h > 0 ? node.bounds : null)
    this.#invalidateEffects()
    const bytes = await this.display.settle()
    return { ms: performance.now() - t0, bytes }
  }

  // A layer's own pixels over `rect` (level 0), straight RGBA rows.
  async readLayer(id: string, rect: Rect): Promise<Uint8Array> {
    const reply = await call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: id, rect, level: 0 })
    return reply.bin
  }

  // The composite over `rect` at display `level`, RGBA rows.
  async readComposite(rect: Rect, level: number): Promise<Uint8Array> {
    const reply = await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect, level })
    return reply.bin
  }

  async sampleComposite(x: number, y: number): Promise<Uint8Array> {
    const reply = await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect: { x, y, w: 1, h: 1 } })
    return reply.bin
  }

  async exportAsset(format: ExportFormat, quality = 92): Promise<AssetRef & { export_report?: CompatReport }> {
    const payload = { document_id: this.id, format, quality }
    const reply = await call<AssetRef & { export_report?: CompatReport }>('document.export', payload, { idempotencyKey: newId('export') })
    return reply.result
  }

  close(): void {
    void call('document.close', { document_id: this.id }).catch(() => undefined)
    this.display.destroy()
  }
}

function unionRect(a: Rect, b: Rect): Rect {
  const x = Math.min(a.x, b.x)
  const y = Math.min(a.y, b.y)
  return { x, y, w: Math.max(a.x + a.w, b.x + b.w) - x, h: Math.max(a.y + a.h, b.y + b.h) - y }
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

// A thumbnail of `max` px on the long side from rows of `channels` bytes per pixel,
// each output pixel the mean of its box (grey input becomes grey RGBA).
function boxThumb(src: Uint8Array, w: number, h: number, channels: 1 | 4, max: number): Thumb {
  const scale = Math.max(1, Math.max(w, h) / max)
  const tw = Math.max(1, Math.round(w / scale))
  const th = Math.max(1, Math.round(h / scale))
  const data = new Uint8ClampedArray(tw * th * 4)
  for (let ty = 0; ty < th; ty++) {
    const y0 = Math.floor((ty * h) / th)
    const y1 = Math.max(y0 + 1, Math.floor(((ty + 1) * h) / th))
    for (let tx = 0; tx < tw; tx++) {
      const x0 = Math.floor((tx * w) / tw)
      const x1 = Math.max(x0 + 1, Math.floor(((tx + 1) * w) / tw))
      const sum: [number, number, number, number] = [0, 0, 0, 0]
      for (let y = y0; y < y1; y++) {
        for (let x = x0; x < x1; x++) {
          const i = (y * w + x) * channels
          if (channels === 1) {
            sum[0] += src[i]!
          } else {
            const a = src[i + 3]!
            // over white, as Photoshop's channel thumbnails show transparent areas
            for (let c = 0; c < 3; c++) sum[c as 0 | 1 | 2] += (src[i + c]! * a + 255 * (255 - a)) / 255
          }
        }
      }
      const n = (y1 - y0) * (x1 - x0)
      const o = (ty * tw + tx) * 4
      if (channels === 1) data.set([sum[0] / n, sum[0] / n, sum[0] / n, 255], o)
      else data.set([sum[0] / n, sum[1] / n, sum[2] / n, 255], o)
    }
  }
  return { width: tw, height: th, data, generation: 0 }
}

// The first read of a mask or channel needs only what the worker stores: the rest is
// its default, which the display fills in (pages it has not loaded take the slot's fill).
// Later full refreshes (undo, a changed default) read everything.
function firstRegion(known: number | undefined, stored: Rect | undefined, full: Rect): Rect {
  return known === undefined && stored ? stored : full
}
