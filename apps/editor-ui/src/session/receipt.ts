import type { DisplayBackend } from '../model/display.ts'
import { effectId, isAdjustment, isEffectChannel, isGroup, nextActive, QUICK_MASK_LAYER } from '../model/layerTree.ts'
import { pageBytes } from '../model/tileReply.ts'
import type { LayerNode, Receipt, Rect, Snapshot } from '../model/types.ts'
import { alignPan } from '../model/viewXf.ts'
import { perf } from '../platform/perf.ts'
import { call } from '../platform/rpc.ts'
import type { CommitOptions, SelectionMask, View } from './session.ts'
import { firstRegion, MASK_VIEW, runLimited, type TileRead, unionRect } from './sessionUtil.ts'
import type { SessionThumbs } from './thumbs.ts'
import { verifyLayer, verifyMask } from './verify.ts'

const PARALLEL = 6
const MASK_BYTES = 8 * 1024 * 1024

type LayerMaskRead = { layer: string; rect: Rect; bytes: Uint8Array | null; generation: number; value: number }

export interface ReceiptHost {
  readonly id: string
  snapshot: Snapshot
  display: DisplayBackend
  activeLayerId: string
  selectedIds: ReadonlySet<string>
  maskTarget: boolean
  filterMaskTarget: boolean
  mask: SelectionMask | null
  reshapeShift: readonly [number, number] | null
  readonly view: View
  readonly maskView: string | null
  readonly activeLayer: LayerNode | undefined
  readonly closed: boolean
  changed(): void
  refreshHistory(): Promise<void>
}

export interface ReceiptParts {
  readonly thumbs: SessionThumbs
  pushLayers(): void
  slotNodes(): LayerNode[]
  invalidateEffects(): void
  newDisplay(): void
  readPixels(id: string, rect: Rect, level: number): Promise<TileRead>
  readTiles(method: string, payload: Record<string, unknown>, bpp: number): Promise<TileRead>
  activeChannel(): string | null
}

export class ReceiptApplier {
  readonly #layerMaskGen = new Map<string, number>()
  readonly #local = new Map<string, number>()
  readonly #host: ReceiptHost
  readonly #parts: ReceiptParts

  constructor(host: ReceiptHost, parts: ReceiptParts) {
    this.#host = host
    this.#parts = parts
  }

  #fullCanvas(): Rect {
    return { x: 0, y: 0, w: this.#host.snapshot.width, h: this.#host.snapshot.height }
  }

  queueLocal(layer: string): void {
    this.#local.set(layer, (this.#local.get(layer) ?? 0) + 1)
  }

  forgetMask(layer: string): void {
    this.#layerMaskGen.delete(layer)
  }

  async reloadMasks(): Promise<void> {
    this.#setLayerMasks(await this.#readLayerMasks(this.#host.snapshot, [], null))
  }

  async #readMask(snapshot: Snapshot): Promise<SelectionMask | null | undefined> {
    const s = snapshot.selection
    const generation = s?.generation ?? -1
    if (this.#host.mask ? this.#host.mask.generation === generation : !s) return undefined
    if (!s || s.bounds.w <= 0 || s.bounds.h <= 0) return null
    const b = s.bounds
    const bytes = new Uint8Array(b.w * b.h)
    const rows = Math.max(1, Math.floor(MASK_BYTES / b.w))
    const jobs: Array<() => Promise<void>> = []
    for (let y = b.y; y < b.y + b.h; y += rows) {
      const part = { x: b.x, y, w: b.w, h: Math.min(rows, b.y + b.h - y) }
      jobs.push(async () => {
        const reply = await call<{ rect: Rect }>('selection.read', { document_id: this.#host.id, rect: part })
        const got = reply.result.rect
        for (let r = 0; r < got.h; r++) bytes.set(reply.bin.subarray(r * got.w, (r + 1) * got.w), (got.y - b.y + r) * b.w + (got.x - b.x))
      })
    }
    await runLimited(jobs, PARALLEL)
    return { rect: { ...b }, bytes, generation }
  }

  #setMask(mask: SelectionMask | null | undefined): void {
    if (mask === undefined) return
    this.#host.mask = mask
    this.#host.display.setSelection(mask ? mask.rect : null, mask?.bytes)
  }

  async loadAll(): Promise<void> {
    const s = this.#host
    const t0 = performance.now()
    this.#parts.pushLayers()
    for (const node of this.#parts.slotNodes()) s.display.invalidate(node.id, this.#fullCanvas(), node.bounds.w > 0 && node.bounds.h > 0 ? node.bounds : null)
    this.#parts.invalidateEffects()
    await s.display.warm(this.#parts.slotNodes().map((n) => n.id))
    s.mask = null
    this.#setMask(await this.#readMask(s.snapshot))
    this.#layerMaskGen.clear()
    this.#setLayerMasks(await this.#readLayerMasks(s.snapshot, [], null))
    perf.span('doc', 'load', performance.now() - t0, { width: s.snapshot.width, height: s.snapshot.height, layers: s.snapshot.nodes.length, t0: Math.round(t0) })
    await s.refreshHistory()
    this.#parts.thumbs.request(s.snapshot.nodes.filter((n) => !isGroup(n) || n.mask).map((n) => n.id))
  }

  async apply(receipt: Receipt, options: CommitOptions = {}): Promise<void> {
    const s = this.#host
    if (s.closed) return
    const t0 = performance.now()
    if (receipt.partial || receipt.snapshot.width !== s.snapshot.width || receipt.snapshot.height !== s.snapshot.height) return this.#reshape(receipt)
    const local = options.localLayer
    const newer = local ? (this.#local.get(local) ?? 0) > 1 : false
    const now = new Set(receipt.snapshot.nodes.map((n) => n.id))
    const fetched: Array<{ layer: string; level: number; rect: Rect; rgba: Uint8Array; wire: number }> = []
    const refreshed: Array<{ layer: string; rect: Rect }> = []
    const jobs: Array<() => Promise<void>> = []
    const bounds = new Map(receipt.snapshot.nodes.map((n) => [n.id, n.bounds] as const))
    if (s.maskView) s.display.invalidate(`${s.maskView}${MASK_VIEW}`, this.#fullCanvas(), this.#fullCanvas())
    for (const r of receipt.affected.rects) {
      if (!now.has(r.layer_id) || r.w <= 0 || r.h <= 0 || r.channel === 'mask' || r.channel === 'fill') continue
      const effect = isEffectChannel(r.channel) ? effectId(r.layer_id, r.channel) : null
      if (!effect && newer && r.layer_id === local) continue
      const id = effect ?? r.layer_id
      const rect = { x: r.x, y: r.y, w: r.w, h: r.h }
      refreshed.push({ layer: id, rect })
      if (effect) bounds.set(effect, rect)
      for (const item of s.display.residentRects(id, rect, undefined, bounds.get(id) ?? null)) {
        jobs.push(async () => {
          const reply = await this.#parts.readPixels(id, item.rect, item.level)
          const got = reply.rect
          if (got.w > 0 && got.h > 0) fetched.push({ layer: id, level: item.level, rect: got, rgba: pageBytes(reply.data, got.w, got.h), wire: reply.wire })
        })
      }
    }
    const maskJob = this.#readMask(receipt.snapshot)
    const layerMaskJob = this.#readLayerMasks(receipt.snapshot, receipt.affected.rects, newer && options.localMask ? (local ?? null) : null, receipt.affected.channel_rects)
    await runLimited(jobs, PARALLEL)
    const mask = await maskJob
    const layerMasks = await layerMaskJob
    const tFetched = performance.now()
    const verify = options.verify && s.display.kind === 'gpu'
    if (verify && local && !newer && !options.localMask) await verifyLayer(s, local, fetched.filter((f) => f.layer === local && f.level === 0))
    if (verify && local && !newer && options.localMask) await verifyMask(s, local, layerMasks.filter((m) => m.layer === local))
    const previous = s.snapshot.nodes
    const before = new Set(previous.map((n) => n.id))
    s.snapshot = receipt.snapshot
    for (const id of before) if (!now.has(id)) s.display.release(id)
    if (!now.has(s.activeLayerId)) s.activeLayerId = nextActive(previous, now, s.activeLayerId) ?? s.snapshot.nodes[s.snapshot.nodes.length - 1]?.id ?? ''
    if (receipt.affected.created.length > 0) s.activeLayerId = receipt.affected.created[receipt.affected.created.length - 1]!
    const kept = [...s.selectedIds].filter((id) => now.has(id) && receipt.affected.created.length === 0)
    s.selectedIds = new Set([...kept, s.activeLayerId])
    options.onApply?.()
    this.#setMask(mask)
    this.#setLayerMasks(layerMasks)
    if (s.filterMaskTarget && !s.activeLayer?.smart?.mask) s.filterMaskTarget = s.maskTarget = false
    if (s.maskTarget && !s.filterMaskTarget && !s.activeLayer?.mask) s.maskTarget = false
    if (s.activeLayer && isAdjustment(s.activeLayer) && s.activeLayer.mask) s.maskTarget = true
    const groups = new Set(s.snapshot.nodes.filter(isGroup).map((n) => n.id))
    for (const id of receipt.affected.created) if (!groups.has(id)) s.display.invalidate(id, this.#fullCanvas(), bounds.get(id) ?? null)
    for (const r of refreshed) s.display.invalidate(r.layer, r.rect, bounds.get(r.layer) ?? null)
    for (const f of fetched) s.display.uploadAt(f.layer, 'pixels', f.level, f.rect, f.rgba)
    this.#parts.pushLayers()
    if (local) {
      const left = Math.max(0, (this.#local.get(local) ?? 1) - 1)
      this.#local.set(local, left)
      if (left === 0) s.display.unpin(local)
    }
    perf.span('sync', 'receipt', performance.now() - t0, { fetchMs: tFetched - t0, bytes: fetched.reduce((n, f) => n + f.wire, 0), skipped: newer })
    await s.refreshHistory()
    this.#parts.thumbs.request([...new Set([...receipt.affected.objects, ...receipt.affected.created])])
    s.changed()
  }

  async #readLayerMasks(
    snapshot: Snapshot,
    rects: Receipt['affected']['rects'],
    skip: string | null,
    channelRects: Receipt['affected']['channel_rects'] = [],
  ): Promise<Array<LayerMaskRead>> {
    const out: Array<LayerMaskRead> = []
    const full = { x: 0, y: 0, w: snapshot.width, h: snapshot.height }
    const jobs: Array<() => Promise<void>> = []
    for (const node of snapshot.nodes) {
      const known = this.#layerMaskGen.get(node.id)
      const shown = node.display_mask
      if (!shown) {
        if (known !== undefined) out.push({ layer: node.id, rect: full, bytes: null, generation: -1, value: 255 })
        continue
      }
      if (known === shown.generation || node.id === skip) continue
      const own = rects.filter((r) => r.layer_id === node.id && r.channel === 'mask' && r.w > 0 && r.h > 0)
      const region = known !== undefined && own.length > 0 ? own.map((r) => ({ x: r.x, y: r.y, w: r.w, h: r.h })).reduce(unionRect) : firstRegion(known, shown.stored, full)
      const bytes = new Uint8Array(region.w * region.h)
      const rows = Math.max(1, Math.floor(MASK_BYTES / Math.max(1, region.w)))
      for (let y = region.y; y < region.y + region.h; y += rows) {
        const part = { x: region.x, y, w: region.w, h: Math.min(rows, region.y + region.h - y) }
        jobs.push(async () => {
          const reply = await this.#parts.readTiles('mask.read', { document_id: this.#host.id, layer_id: node.id, rect: part }, 1)
          const got = reply.rect
          const bin = pageBytes(reply.data, got.w, got.h)
          for (let r = 0; r < got.h; r++) bytes.set(bin.subarray(r * got.w, (r + 1) * got.w), (got.y - region.y + r) * region.w + (got.x - region.x))
        })
      }
      out.push({ layer: node.id, rect: region, bytes, generation: shown.generation, value: shown.default })
    }
    const active = this.#parts.activeChannel()
    const quick = snapshot.channels?.find((c) => c.quick_mask) ?? snapshot.channels?.find((c) => c.id === active)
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
          const reply = await this.#parts.readTiles('channel.read', { document_id: this.#host.id, channel_id: quick.id, rect: part }, 1)
          const got = reply.rect
          const bin = pageBytes(reply.data, got.w, got.h)
          for (let r = 0; r < got.h; r++) bytes.set(bin.subarray(r * got.w, (r + 1) * got.w), (got.y - region.y + r) * region.w + (got.x - region.x))
        })
      }
      jobs.push(...parts)
      out.push({ layer: QUICK_MASK_LAYER, rect: region, bytes, generation: quick.generation, value: quick.default })
    }
    await runLimited(jobs, PARALLEL)
    return out
  }

  #setLayerMasks(masks: ReadonlyArray<LayerMaskRead>): void {
    for (const m of masks) {
      if (!m.bytes) {
        this.#layerMaskGen.delete(m.layer)
        this.#parts.thumbs.maskThumbs.delete(m.layer)
        continue
      }
      this.#host.display.uploadMask(m.layer, m.rect, m.bytes, m.value)
      this.#layerMaskGen.set(m.layer, m.generation)
    }
  }

  async #reshape(receipt: Receipt): Promise<void> {
    const s = this.#host
    const t0 = performance.now()
    const old = s.display
    const scale = s.view.zoom * (globalThis.devicePixelRatio || 1)
    const shift = s.reshapeShift
    s.reshapeShift = null
    const [px, py] = shift
      ? alignPan(s.view, s.view.panX - shift[0] * scale, s.view.panY - shift[1] * scale)
      : alignPan(s.view, s.view.panX + ((s.snapshot.width - receipt.snapshot.width) * scale) / 2, s.view.panY + ((s.snapshot.height - receipt.snapshot.height) * scale) / 2)
    s.view.panX = px
    s.view.panY = py
    s.snapshot = receipt.snapshot
    this.#parts.newDisplay()
    const created = receipt.affected.created.filter((id) => s.snapshot.nodes.some((n) => n.id === id))
    if (created.length > 0) s.activeLayerId = created[created.length - 1]!
    if (!s.snapshot.nodes.some((n) => n.id === s.activeLayerId)) s.activeLayerId = s.snapshot.nodes[s.snapshot.nodes.length - 1]?.id ?? ''
    try {
      await this.loadAll()
    } finally {
      old.destroy()
    }
    perf.span('sync', 'reshape', performance.now() - t0, { width: s.snapshot.width, height: s.snapshot.height })
    s.changed()
  }
}
