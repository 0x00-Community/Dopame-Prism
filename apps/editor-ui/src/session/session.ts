import type { DisplayBackend, DisplayFactory } from '../model/display.ts'
import { alignPan } from '../model/viewXf.ts'
import { channelViewMixer, GRAYSCALE_MIXER } from '../model/adjustments.ts'
import type { AssetRef } from './assets.ts'
import { perf } from '../platform/perf.ts'
import { call, newId } from '../platform/rpc.ts'
import type { EditOp } from '../model/ops.ts'
import { displayProgram, effectId, effectLayers, isAdjustment, isEffectChannel, isGroup, nextActive, ownsPixels, parseEffectId, QUICK_MASK_LAYER } from '../model/layerTree.ts'
import type { DisplaySpace, ProfilePolicy, ProfileProbe, ProfileReport } from '../model/colorProfile.ts'
import { type CmykProof, LUT_SIZE, lutFromWire, type ProofLut, type ProofProfile } from '../model/proofLut.ts'
import { type Adjustment, type ChannelInfo, type CompatReport, type ExportFormat, type HistoryEntry, type LayerNode, type Receipt, type Rect, type Snapshot, type WireColorStop } from '../model/types.ts'
import { GoldenDiff } from '../platform/golden.ts'
import { type Thumb, unionRect, runLimited, boxThumb, firstRegion } from './sessionUtil.ts'
import { buildTransaction } from './transaction.ts'
import { Disposer } from '../platform/dispose.ts'
import { type PageData, pageBytes, type TileReply, tileData } from '../model/tileReply.ts'
import type { HistoryMemory, HistorySourceRef } from '../model/memory.ts'
import type { DocSource } from '../model/saveTarget.ts'

interface TileRead {
  readonly rect: Rect
  readonly data: PageData
  readonly wire: number
}

const GHOST = '::outside'
const MASK_VIEW = '::maskview'


export class DocumentClosed extends Error {
  constructor(id: string) {
    super(`document ${id} is closed`)
  }
}

export type { Thumb } from './sessionUtil.ts'

export interface CommitOptions {
  readonly bin?: Uint8Array
  readonly onApply?: () => void
  readonly localLayer?: string
  readonly verify?: boolean
  readonly localMask?: boolean
  readonly amend?: boolean
  readonly preview?: boolean
  readonly cancellable?: boolean
}

export interface View {
  zoom: number
  panX: number
  panY: number
  rotation: number
  flip?: boolean
}

const CHUNK = 1024
const PARALLEL = 6
const MASK_BYTES = 8 * 1024 * 1024

export interface SelectionMask {
  readonly rect: Rect
  readonly bytes: Uint8Array
  readonly generation: number
}

const GRAY_MODE_LAYER = '\u0000gray-mode'
const DUOTONE_LAYER = '\u0000duotone-mode'
const CHANNEL_VIEW_LAYER = '\u0000channel-view'
export type ColorChannel = 'red' | 'green' | 'blue'
const COLOR_CHANNELS: readonly ColorChannel[] = ['red', 'green', 'blue']

export class DocumentSession {
  static historyLimit = 50
  static historyBudget = 0
  static automaticHistoryBudget = 0

  readonly id: string
  display: DisplayBackend
  #factory: DisplayFactory
  snapshot: Snapshot
  activeLayerId: string
  mask: SelectionMask | null = null
  history: HistoryEntry[] = []
  snapshots: Array<{ readonly index: number; readonly name: string }> = []
  reshapeShift: readonly [number, number] | null = null
  historyCursor = 0
  historyView: { entries: HistoryEntry[]; cursor: number } = { entries: [], cursor: 0 }
  historySource = 0
  historySnapshotSource: number | null = null
  historyMemory: HistoryMemory | null = null
  #historyPseudo: string | null = null
  readonly thumbs = new Map<string, Thumb>()
  readonly maskThumbs = new Map<string, Thumb>()
  maskTarget = false
  readonly #layerMaskGen = new Map<string, number>()
  view: View = { zoom: 1, panX: 0, panY: 0, rotation: 0 }
  fitted = false
  #queue: Promise<unknown> = Promise.resolve()
  readonly #local = new Map<string, number>()
  #listeners = new Set<() => void>()
  #thumbTimer: ReturnType<typeof setTimeout> | null = null
  #closed = false
  readonly #owned = new Disposer()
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
    return this.#factory(this.snapshot.width, this.snapshot.height, async (rect, level, raw) => {
      const reply = await this.#readTiles('composite.read', { document_id: this.id, rect, level, to_srgb: !raw }, 4)
      const got = reply.rect
      return got.w === rect.w && got.h === rect.h ? pageBytes(reply.data, got.w, got.h) : null
    })
  }

  async #readTiles(method: string, payload: Record<string, unknown>, bpp: number): Promise<TileRead> {
    const reply = await call<TileReply>(method, { ...payload, uniform_ok: true })
    return { rect: reply.result.rect, data: tileData(reply.result, reply.bin, bpp), wire: reply.bin.byteLength }
  }

  #attachLoader(): void {
    this.display.setLoader(
      async (layerId, kind, level, rect) => {
        const reply =
          kind !== 'mask'
            ? await this.#readPixels(layerId, rect, level)
            : layerId === QUICK_MASK_LAYER
              ? await this.#readTiles('channel.read', { document_id: this.id, channel_id: this.channelTarget ?? 'Q', rect, level }, 1)
              : await this.#readTiles('mask.read', { document_id: this.id, layer_id: layerId, rect, level }, 1)
        const got = reply.rect
        return got.w === rect.w && got.h === rect.h ? reply.data : null
      },
      () => this.onRedraw(),
    )
  }

  historySourceId(layerId: string): { id: string; step: number; snapshot: number | null } {
    if (this.historySource > this.historyCursor) this.historySource = 0
    const step = this.historySource
    const snapshot = this.historySnapshotSource
    const id =
      snapshot !== null ? `${layerId}@s${snapshot}@snapshot` : `${layerId}@${step}@${step === 0 ? 'snapshot' : this.history[step - 1]!.transaction_id}`
    if (this.#historyPseudo !== id) {
      if (this.#historyPseudo) this.display.release(this.#historyPseudo)
      this.display.invalidate(id, this.#fullCanvas(), this.#fullCanvas())
    }
    this.#historyPseudo = id
    return { id, step, snapshot }
  }

  async setHistorySource(source: HistorySourceRef): Promise<void> {
    const arg = 'snapshot' in source ? { source_snapshot: source.snapshot } : { source_step: source.step }
    const reply = await call<{ source: HistorySourceRef | null; memory: HistoryMemory }>('history.configure', { document_id: this.id, ...arg })
    this.#adoptSource(reply.result.source)
    this.historyMemory = reply.result.memory
    this.changed()
  }

  #adoptSource(source: HistorySourceRef | null): void {
    if (!source) return
    if ('snapshot' in source) {
      this.historySnapshotSource = source.snapshot
    } else {
      this.historySnapshotSource = null
      this.historySource = source.step
    }
  }

  #ghosts = new Map<string, { dx: number; dy: number }>()

  maskView: string | null = null

  toggleMaskView(id: string | null): void {
    const next = id && this.maskView !== id ? id : null
    if (this.maskView) this.display.release(`${this.maskView}${MASK_VIEW}`)
    this.maskView = next
    this.#pushLayers()
    if (next) this.display.invalidate(`${next}${MASK_VIEW}`, this.#fullCanvas(), this.#fullCanvas())
    this.changed()
  }

  smartLink: { readonly parent: string; readonly layer: string } | null = null

  source: (DocSource & { readonly handle: FileSystemFileHandle }) | null = null

  #savedAt: string | null = null

  #stepKey(): string {
    return this.history[this.historyCursor - 1]?.transaction_id ?? ''
  }

  get modified(): boolean {
    return this.#savedAt !== null && this.#savedAt !== this.#stepKey()
  }

  savePoint(): string {
    return this.#stepKey()
  }

  markSaved(at = this.#stepKey()): void {
    this.#savedAt = at
    this.changed()
  }

  keepModified(modified: boolean): void {
    this.#savedAt = modified ? '\u0000purged' : this.#stepKey()
    this.changed()
  }

  async readSmartSource(layer: string): Promise<{ rect: Rect; bin: Uint8Array }> {
    const reply = await call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: layer, channel: 'smart_source' })
    return { rect: reply.result.rect, bin: reply.bin }
  }

  async layersAt(x: number, y: number): Promise<string[]> {
    if (x < 0 || y < 0 || x >= this.snapshot.width || y >= this.snapshot.height) return []
    const ids = this.snapshot.nodes.filter((n) => n.visible && ownsPixels(n)).map((n) => n.id)
    const hits = await Promise.all(
      ids.map(async (id) => {
        const r = await call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: id, rect: { x, y, w: 1, h: 1 } })
        return (r.bin[3] ?? 0) > 0 ? id : null
      }),
    )
    return hits.filter((id): id is string => id !== null).reverse()
  }

  #ghostKeys = new Map<string, string>()

  #ghostKey(layerId: string): string | null {
    const node = this.snapshot.nodes.find((n) => n.id === layerId)
    const f = node?.outside
    return node && f ? `${node.generation}:${f.x},${f.y},${f.w},${f.h}:${this.display.displayLevel}` : null
  }

  prepareGhost(layerId: string): void {
    const key = this.#ghostKey(layerId)
    if (!key || this.#ghostKeys.get(layerId) === key) return
    this.#ghostKeys.set(layerId, key)
    const id = `${layerId}${GHOST}`
    const level = this.display.displayLevel
    const n = 2 ** level
    const rect = { x: 0, y: 0, w: Math.ceil(this.snapshot.width / n), h: Math.ceil(this.snapshot.height / n) }
    void this.#readPixels(id, rect, level)
      .then((reply) => {
        if (this.#ghostKeys.get(layerId) !== key || this.#closed) return
        this.display.invalidate(id, this.#fullCanvas(), this.#fullCanvas())
        const got = reply.rect
        if (got.w > 0 && got.h > 0) this.display.uploadAt(id, 'pixels', level, got, pageBytes(reply.data, got.w, got.h))
        this.changed()
      })
      .catch(() => this.#ghostKeys.delete(layerId))
  }

  setGhost(layerId: string, dx: number, dy: number): void {
    const node = this.snapshot.nodes.find((n) => n.id === layerId)
    const f = node?.outside
    if (!f) return
    const id = `${layerId}${GHOST}`
    if (!this.#ghosts.has(layerId)) {
      this.#ghosts.set(layerId, { dx, dy })
      this.prepareGhost(layerId)
      this.#pushLayers()
    }
    const s = Math.min(1, this.snapshot.width / f.w, this.snapshot.height / f.h)
    this.display.setTransform(id, [s, 0, 0, s, -s * (f.x + dx), -s * (f.y + dy)], s < 1)
  }

  clearGhosts(): void {
    if (this.#ghosts.size === 0) return
    for (const id of this.#ghosts.keys()) this.display.setTransform(`${id}${GHOST}`, null)
    this.#ghosts.clear()
    this.#pushLayers()
  }

  #readPixels(id: string, rect: Rect, level: number): Promise<TileRead> {
    const read = (payload: Record<string, unknown>) => this.#readTiles('layer.read', { document_id: this.id, rect, level, ...payload }, 4)
    if (id.endsWith(MASK_VIEW)) return read({ layer_id: id.slice(0, -MASK_VIEW.length), channel: 'mask_gray' })
    if (id.endsWith(GHOST)) return read({ layer_id: id.slice(0, -GHOST.length), channel: 'outside', fit: true })
    const at = id.indexOf('@')
    const from = id.split('@')[1] ?? ''
    if (at > 0) return read({ layer_id: id.slice(0, at), ...(from.startsWith('s') ? { source_snapshot: Number(from.slice(1)) } : { step: Number(from) }) })
    const fx = parseEffectId(id)
    return read({ layer_id: fx ? fx.layer : id, ...(fx ? { channel: fx.channel } : {}) })
  }

  async readLayerLevel(layerId: string, level: number): Promise<{ rect: Rect; rgba: Uint8Array }> {
    const reply = await call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: layerId, level })
    return { rect: reply.result.rect, rgba: reply.bin }
  }

  #effects = new Set<string>()

  #invalidateEffects(): void {
    for (const e of effectLayers(this.snapshot.nodes, this.snapshot.width, this.snapshot.height)) this.display.invalidate(e.id, this.#fullCanvas(), e.bounds)
  }

  #fullCanvas(): Rect {
    return { x: 0, y: 0, w: this.snapshot.width, h: this.snapshot.height }
  }

  static async create(factory: DisplayFactory, name: string, width: number, height: number, background: 'white' | 'transparent', profile = 'srgb'): Promise<DocumentSession> {
    const reply = await call<Snapshot>('document.create', { name, width, height, background, profile }, { idempotencyKey: newId('create') })
    return DocumentSession.#loaded(new DocumentSession(factory, reply.result))
  }

  static async #loaded(session: DocumentSession): Promise<DocumentSession> {
    try {
      await session.#loadAll()
      const configured = await call<{ automatic_budget_bytes: number }>('history.configure', { limit: DocumentSession.historyLimit, budget_bytes: DocumentSession.historyBudget })
      DocumentSession.automaticHistoryBudget = configured.result.automatic_budget_bytes
      await session.setHistorySource({ step: 0 })
      session.markSaved()
      return session
    } catch (error) {
      session.close()
      throw error
    }
  }

  static async duplicate(factory: DisplayFactory, source: DocumentSession, name: string): Promise<DocumentSession> {
    await source.idle()
    const reply = await call<Snapshot>('document.duplicate', { document_id: source.id, name }, { idempotencyKey: newId('duplicate') })
    return DocumentSession.#loaded(new DocumentSession(factory, reply.result))
  }

  static async fromSnapshot(factory: DisplayFactory, snapshot: Snapshot): Promise<DocumentSession> {
    return DocumentSession.#loaded(new DocumentSession(factory, snapshot))
  }

  static async openAsset(
    factory: DisplayFactory,
    name: string,
    asset: AssetRef,
    policy: ProfilePolicy = 'keep',
  ): Promise<{ session: DocumentSession; report: CompatReport | null; profile: ProfileReport | null }> {
    const payload = { name, asset_id: asset.asset_id, profile_policy: policy }
    const reply = await call<Snapshot & { import_report?: CompatReport; profile_report?: ProfileReport }>('document.open', payload, { idempotencyKey: newId('open') })
    const session = await DocumentSession.#loaded(new DocumentSession(factory, reply.result))
    return { session, report: reply.result.import_report ?? null, profile: reply.result.profile_report ?? null }
  }

  static async probeProfile(asset: AssetRef): Promise<ProfileProbe> {
    return (await call<ProfileProbe>('asset.profile', { asset_id: asset.asset_id })).result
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

  get #slotNodes(): LayerNode[] {
    return this.snapshot.nodes.filter((n) => !isGroup(n))
  }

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
    if (!node) return
    if (this.#activeChannel) this.setChannelTarget(null)
    this.maskTarget = (mask || (!!node && isAdjustment(node))) && !!node?.mask
    this.activeLayerId = id
    this.selectedIds = new Set([id])
    this.#pushLayers()
    this.changed()
  }

  selectedIds: ReadonlySet<string> = new Set()

  selectLayers(ids: readonly string[], active: string): void {
    this.setActive(active)
    this.selectedIds = new Set([...ids, active])
    this.changed()
  }

  withLinked(ids: readonly string[]): string[] {
    const groups = new Set(ids.map((id) => this.snapshot.nodes.find((n) => n.id === id)?.link).filter((g): g is string => !!g))
    if (!groups.size) return [...ids]
    const extra = this.snapshot.nodes.filter((n) => n.link && groups.has(n.link) && !ids.includes(n.id)).map((n) => n.id)
    return [...ids, ...extra]
  }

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
    perf.span('doc', 'load', performance.now() - t0, { width: this.snapshot.width, height: this.snapshot.height, layers: this.snapshot.nodes.length, t0: Math.round(t0) })
    await this.refreshHistory()
    this.#requestThumbs(this.snapshot.nodes.filter((n) => !isGroup(n) || n.mask).map((n) => n.id))
  }

  #pushLayers(): void {
    const program = displayProgram(this.snapshot.nodes, this.#adjusting)
    if (this.maskView && this.snapshot.nodes.some((n) => n.id === this.maskView && n.mask)) {
      program.push({ id: `${this.maskView}${MASK_VIEW}`, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255 })
    } else this.maskView = null
    for (const layer of this.#ghosts.keys()) {
      const at = program.findIndex((m) => m.id === layer)
      if (at >= 0) program.splice(at + 1, 0, { ...program[at]!, id: `${layer}${GHOST}`, mask: 0, overlay: undefined, gradient: undefined })
    }
    const effects = new Set(program.filter((m) => parseEffectId(m.id)).map((m) => m.id))
    for (const id of this.#effects) if (!effects.has(id)) this.display.release(id)
    this.#effects = effects
    const mode = this.snapshot.color_mode
    if (mode === 'gray' || mode === 'duotone' || mode === 'bitmap') program.push({ id: GRAY_MODE_LAYER, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'adjust', adjust: GRAYSCALE_MIXER })
    const duotone = this.#duotonePreview ?? (mode === 'duotone' ? this.snapshot.duotone?.stops : undefined)
    if (duotone && (mode === 'gray' || mode === 'duotone'))
      program.push({ id: DUOTONE_LAYER, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'adjust', adjust: { kind: 'gradient_map', params: {}, stops: duotone } })
    else if (this.#duotoneShown) this.display.release(DUOTONE_LAYER)
    this.#duotoneShown = !!duotone
    const single = this.channelSolo ? this.colorChannel : null
    if (single) program.push({ id: CHANNEL_VIEW_LAYER, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'adjust', adjust: channelViewMixer(single) })
    else if (this.#channelViewShown) this.display.release(CHANNEL_VIEW_LAYER)
    this.#channelViewShown = !!single
    const quick = this.overlayChannel
    if (quick) program.push({ id: QUICK_MASK_LAYER, visible: true, opacity: quick.opacity ?? 0.5, mode: 0, mask: 1, maskValue: quick.default, op: 'quickmask', solo: this.channelSolo, overlay: { color: quick.color ?? [255, 0, 0], opacity: quick.opacity ?? 0.5, mode: 0 } })
    else if (this.#quickShown) this.display.release(QUICK_MASK_LAYER)
    this.#quickShown = !!quick
    this.display.setLayers(program, quick ? QUICK_MASK_LAYER : this.activeLayerId)
    this.display.setColor(this.snapshot.color?.profile ?? null)
  }

  #quickShown = false
  #channelViewShown = false
  #duotoneShown = false
  #duotonePreview: readonly WireColorStop[] | null = null

  get channels(): readonly ChannelInfo[] {
    return this.snapshot.channels ?? []
  }

  get quickMask(): ChannelInfo | null {
    return this.channels.find((c) => c.quick_mask) ?? null
  }

  #activeChannel: string | null = null

  get overlayChannel(): ChannelInfo | null {
    return this.quickMask ?? this.channels.find((c) => c.id === this.#activeChannel) ?? null
  }

  #channelSolo = true

  get channelSolo(): boolean {
    return !this.quickMask && (!!this.overlayChannel || !!this.colorChannel) && this.#channelSolo
  }

  get colorChannel(): ColorChannel | null {
    if (this.quickMask || (this.snapshot.color_mode && this.snapshot.color_mode !== 'rgb')) return null
    return COLOR_CHANNELS.find((c) => c === this.#activeChannel) ?? null
  }

  previewDuotone(stops: readonly WireColorStop[] | null): void {
    this.#duotonePreview = stops
    this.#pushLayers()
    this.onRedraw()
  }

  setChannelSolo(solo: boolean): void {
    if (this.#channelSolo === solo) return
    this.#channelSolo = solo
    this.#pushLayers()
    this.changed()
  }

  get channelTarget(): string | null {
    return this.overlayChannel?.id ?? null
  }

  setChannelTarget(id: string | null): void {
    if (this.quickMask || this.#activeChannel === id) return
    this.#activeChannel = id
    this.#channelSolo = true
    this.maskTarget = false
    this.#layerMaskGen.delete(QUICK_MASK_LAYER)
    this.display.release(QUICK_MASK_LAYER)
    this.#quickShown = false
    this.#pushLayers()
    this.changed()
    void this.#readLayerMasks(this.snapshot, [], null).then((masks) => {
      this.#setLayerMasks(masks)
      this.#pushLayers()
      this.changed()
    })
  }

  get canReselect(): boolean {
    return !!this.snapshot.can_reselect && !this.quickMask
  }

  readonly channelThumbs = new Map<string, Thumb>()
  colorThumbs: { rgb: Thumb; r: Thumb; g: Thumb; b: Thumb } | null = null
  #channelsTimer: ReturnType<typeof setTimeout> | null = null

  requestChannelThumbs(): void {
    if (this.#channelsTimer || this.#closed) return
    this.#channelsTimer = setTimeout(() => {
      this.#channelsTimer = null
      if (this.#closed) return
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
      this.#ensureOpen()
      const t0 = performance.now()
      const amend = options.amend && this.#lastCommit?.label === label ? this.#lastCommit.tx : undefined
      const transaction = buildTransaction({
        documentId: this.id,
        revision: this.snapshot.revision,
        label,
        operations,
        ...(amend ? { amend } : {}),
        ...(options.preview ? { preview: true } : {}),
        ...(this.colorChannel ? { channel: this.colorChannel } : {}),
      })
      if (options.cancellable) this.#running = transaction.transaction_id
      const reply = await call<Receipt>(
        'edit.commit',
        { document_id: this.id, transaction },
        { bin: options.bin, idempotencyKey: transaction.transaction_id, traceId: transaction.transaction_id },
      ).finally(() => {
        if (this.#running === transaction.transaction_id) this.#running = null
      })
      this.#lastCommit = { label, tx: reply.result.transaction_id }
      await this.#apply(reply.result, options)
      perf.span('edit', label, performance.now() - t0, { workerMs: reply.workerMs, rpcMs: reply.totalMs })
      return reply.result
    }
    const next = this.#queue.then(run, run)
    this.#queue = next.catch(() => undefined)
    return next
  }

  idle(): Promise<void> {
    return this.#queue.then(() => undefined)
  }

  #running: string | null = null

  cancelRunning(): boolean {
    const tx = this.#running
    if (!tx) return false
    this.#running = null
    void call<{ cancelled: boolean }>('job.cancel', { transaction_id: tx }).catch(() => undefined)
    return true
  }

  #preview: { readonly tx: string; readonly sig: string } | null = null
  #lastCommit: { readonly label: string; readonly tx: string } | null = null

  #previewOnTop(): boolean {
    return !!this.#preview && this.history[this.historyCursor - 1]?.transaction_id === this.#preview.tx
  }

  async commitPreview(label: string, operations: EditOp[], sig: string, options: CommitOptions = {}): Promise<void> {
    const amend = !!options.amend && this.#previewOnTop()
    if (!amend) await this.dropPreview()
    await this.commit(label, operations, { ...options, amend, preview: true })
    const top = this.history[this.historyCursor - 1]
    this.#preview = top ? { tx: top.transaction_id, sig } : null
  }

  async dropPreview(): Promise<void> {
    const preview = this.#previewOnTop() ? this.#preview : null
    this.#preview = null
    if (preview) await this.#run('edit.preview.drop', { transaction_id: preview.tx })
  }

  keepPreview(sig?: string): boolean {
    const preview = this.#preview
    const kept = !!preview && this.#previewOnTop() && (sig === undefined || preview.sig === sig)
    if (!kept) return false
    this.#preview = null
    const run = async () => {
      this.#ensureOpen()
      await call('edit.preview.keep', { document_id: this.id, transaction_id: preview.tx })
      await this.refreshHistory()
    }
    this.#queue = this.#queue.then(run, run).catch(() => undefined)
    return true
  }

  undo(): Promise<Receipt | null> {
    return this.#step('edit.undo')
  }

  redo(): Promise<Receipt | null> {
    return this.#step('edit.redo')
  }

  #step(method: 'edit.undo' | 'edit.redo'): Promise<Receipt | null> {
    const ready = () => (method === 'edit.undo' ? this.historyCursor > 0 : this.historyCursor < this.history.length)
    return this.#run(method, {}, ready)
  }

  #run(method: 'edit.undo' | 'edit.redo' | 'edit.preview.drop', extra: Record<string, string> = {}, ready = () => true): Promise<Receipt | null> {
    const run = async () => {
      this.#ensureOpen()
      if (!ready()) return null
      const payload = { document_id: this.id, expected_revision: this.snapshot.revision, ...extra }
      const reply = await call<Receipt>(method, payload, { idempotencyKey: newId(method) })
      await this.#apply(reply.result)
      return reply.result
    }
    const next = this.#queue.then(run, run)
    this.#queue = next.catch(() => undefined)
    return next
  }

  async #apply(receipt: Receipt, options: CommitOptions = {}): Promise<void> {
    if (this.#closed) return
    const t0 = performance.now()
    if (receipt.snapshot.width !== this.snapshot.width || receipt.snapshot.height !== this.snapshot.height) return this.#reshape(receipt)
    const local = options.localLayer
    const newer = local ? (this.#local.get(local) ?? 0) > 1 : false
    const now = new Set(receipt.snapshot.nodes.map((n) => n.id))
    const fetched: Array<{ layer: string; level: number; rect: Rect; rgba: Uint8Array; wire: number }> = []
    const refreshed: Array<{ layer: string; rect: Rect }> = []
    const jobs: Array<() => Promise<void>> = []
    const bounds = new Map(receipt.snapshot.nodes.map((n) => [n.id, n.bounds] as const))
    if (this.maskView) this.display.invalidate(`${this.maskView}${MASK_VIEW}`, this.#fullCanvas(), this.#fullCanvas())
    for (const r of receipt.affected.rects) {
      if (!now.has(r.layer_id) || r.w <= 0 || r.h <= 0 || r.channel === 'mask' || r.channel === 'fill') continue
      const effect = isEffectChannel(r.channel) ? effectId(r.layer_id, r.channel) : null
      if (!effect && newer && r.layer_id === local) continue
      const id = effect ?? r.layer_id
      const rect = { x: r.x, y: r.y, w: r.w, h: r.h }
      refreshed.push({ layer: id, rect })
      if (effect) bounds.set(effect, rect)
      for (const item of this.display.residentRects(id, rect, undefined, bounds.get(id) ?? null)) {
        jobs.push(async () => {
          const reply = await this.#readPixels(id, item.rect, item.level)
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
    const verify = options.verify && this.display.kind === 'gpu'
    if (verify && local && !newer && !options.localMask) await this.#verify(local, fetched.filter((f) => f.layer === local && f.level === 0))
    if (verify && local && !newer && options.localMask) await this.#verifyMask(local, layerMasks.filter((m) => m.layer === local))
    const previous = this.snapshot.nodes
    const before = new Set(previous.map((n) => n.id))
    this.snapshot = receipt.snapshot
    for (const id of before) if (!now.has(id)) this.display.release(id)
    if (!now.has(this.activeLayerId)) this.activeLayerId = nextActive(previous, now, this.activeLayerId) ?? this.snapshot.nodes[this.snapshot.nodes.length - 1]?.id ?? ''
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
    perf.span('sync', 'receipt', performance.now() - t0, { fetchMs: tFetched - t0, bytes: fetched.reduce((n, f) => n + f.wire, 0), skipped: newer })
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
          const reply = await this.#readTiles('mask.read', { document_id: this.id, layer_id: node.id, rect: part }, 1)
          const got = reply.rect
          const bin = pageBytes(reply.data, got.w, got.h)
          for (let r = 0; r < got.h; r++) bytes.set(bin.subarray(r * got.w, (r + 1) * got.w), (got.y - region.y + r) * region.w + (got.x - region.x))
        })
      }
      out.push({ layer: node.id, rect: region, bytes, generation: shown.generation, value: shown.default })
    }
    const quick = snapshot.channels?.find((c) => c.quick_mask) ?? snapshot.channels?.find((c) => c.id === this.#activeChannel)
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
          const reply = await this.#readTiles('channel.read', { document_id: this.id, channel_id: quick.id, rect: part }, 1)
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
    const scale = this.view.zoom * (globalThis.devicePixelRatio || 1)
    const shift = this.reshapeShift
    this.reshapeShift = null
    const [px, py] = shift
      ? alignPan(this.view, this.view.panX - shift[0] * scale, this.view.panY - shift[1] * scale)
      : alignPan(this.view, this.view.panX + ((this.snapshot.width - receipt.snapshot.width) * scale) / 2, this.view.panY + ((this.snapshot.height - receipt.snapshot.height) * scale) / 2)
    this.view.panX = px
    this.view.panY = py
    this.snapshot = receipt.snapshot
    this.display = this.#createDisplay()
    this.#attachLoader()
    const created = receipt.affected.created.filter((id) => this.snapshot.nodes.some((n) => n.id === id))
    if (created.length > 0) this.activeLayerId = created[created.length - 1]!
    if (!this.snapshot.nodes.some((n) => n.id === this.activeLayerId)) this.activeLayerId = this.snapshot.nodes[this.snapshot.nodes.length - 1]?.id ?? ''
    try {
      await this.#loadAll()
    } finally {
      old.destroy()
    }
    perf.span('sync', 'reshape', performance.now() - t0, { width: this.snapshot.width, height: this.snapshot.height })
    this.changed()
  }

  replaceDisplay(factory: DisplayFactory): Promise<void> {
    const run = async () => {
      if (this.#closed) return
      const t0 = performance.now()
      const old = this.display
      this.#factory = factory
      this.display = this.#createDisplay()
      this.#attachLoader()
      this.#historyPseudo = null
      this.#ghosts.clear()
      this.#effects = new Set()
      this.#quickShown = false
      this.#channelViewShown = false
      this.#duotoneShown = false
      try {
        await this.#loadAll()
        if (this.maskView) this.display.invalidate(`${this.maskView}${MASK_VIEW}`, this.#fullCanvas(), this.#fullCanvas())
      } finally {
        old.destroy()
      }
      perf.span('sync', 'display rebuilt', performance.now() - t0, { kind: this.display.kind, width: this.snapshot.width, height: this.snapshot.height })
      this.changed()
    }
    const next = this.#queue.then(run, run)
    this.#queue = next.catch(() => undefined)
    return next
  }

  async refreshHistory(): Promise<void> {
    const reply = await call<{
      entries: HistoryEntry[]
      cursor: number
      snapshots?: Array<{ index: number; name: string }>
      preview?: { transaction_id: string; parked: HistoryEntry[] }
      source?: HistorySourceRef | null
      memory?: HistoryMemory
    }>('history.list', { document_id: this.id })
    const { entries, cursor, preview } = reply.result
    this.#adoptSource(reply.result.source ?? null)
    this.historyMemory = reply.result.memory ?? null
    this.history = entries
    this.historyCursor = cursor
    this.historyView = preview ? { entries: [...entries.slice(0, cursor - 1), ...preview.parked], cursor: cursor - 1 } : { entries, cursor }
    this.snapshots = reply.result.snapshots ?? []
    this.changed()
  }

  async takeSnapshot(): Promise<void> {
    const reply = await call<{ snapshots: Array<{ index: number; name: string }> }>('history.snapshot', { document_id: this.id })
    this.snapshots = reply.result.snapshots
    this.changed()
  }

  #requestThumbs(ids: readonly string[]): void {
    if (this.#closed) return
    for (const id of ids) this.#thumbWanted.add(id)
    if (this.#thumbTimer) return
    this.#thumbTimer = setTimeout(() => {
      this.#thumbTimer = null
      if (this.#closed) return
      const wanted = [...this.#thumbWanted]
      this.#thumbWanted.clear()
      void Promise.all(wanted.map((id) => this.#thumb(id))).then(() => this.changed())
    }, 120)
  }

  async #thumb(id: string): Promise<void> {
    const node = this.snapshot.nodes.find((n) => n.id === id)
    if (!node || (isGroup(node) && !node.mask)) return
    try {
      if (ownsPixels(node) && this.thumbs.get(id)?.generation !== node.generation) {
        const reply = await call<{ width: number; height: number }>('layer.thumbnail', { document_id: this.id, layer_id: id, max: 64 })
        this.thumbs.set(id, { width: reply.result.width, height: reply.result.height, data: new Uint8ClampedArray(reply.bin), generation: node.generation })
      }
      if (node.mask && this.maskThumbs.get(id)?.generation === node.mask.generation) return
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

  async readLayer(id: string, rect: Rect): Promise<Uint8Array> {
    const reply = await call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: id, rect, level: 0 })
    return reply.bin
  }

  async readComposite(rect: Rect, level: number, display = false): Promise<Uint8Array> {
    const reply = await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect, level, to_srgb: display })
    return reply.bin
  }

  async readEdges(rect: Rect): Promise<Uint8Array> {
    const reply = await call<{ rect: Rect }>('edges.read', { document_id: this.id, rect })
    return reply.bin
  }

  async proofLut(proof: CmykProof, display: DisplaySpace): Promise<{ lut: ProofLut; buildMs: number; name: string }> {
    const reply = await call<{ size: number; out_of_gamut: number; build_ms: number; name: string }>('proof.lut', {
      document_id: this.id,
      profile: proof.profile,
      intent: proof.intent,
      bpc: proof.bpc,
      simulate: proof.simulate,
      display,
      size: LUT_SIZE,
    })
    const r = reply.result
    return { lut: lutFromWire(reply.bin, r.size, r.out_of_gamut), buildMs: r.build_ms, name: r.name }
  }

  async histogram(): Promise<{ r: number[]; g: number[]; b: number[]; l: number[] }> {
    const reply = await call<{ r: number[]; g: number[]; b: number[]; l: number[] }>('composite.histogram', { document_id: this.id })
    return reply.result
  }

  async sampleArea(x: number, y: number, size: number, layer: string | null): Promise<[number, number, number]> {
    const r = Math.floor(size / 2)
    const x0 = Math.max(0, x - r)
    const y0 = Math.max(0, y - r)
    const rect = { x: x0, y: y0, w: Math.min(this.snapshot.width, x + r + 1) - x0, h: Math.min(this.snapshot.height, y + r + 1) - y0 }
    const reply = layer
      ? await call<{ rect: Rect }>('layer.read', { document_id: this.id, layer_id: layer, rect })
      : await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect })
    const px = reply.bin
    let a = 0
    const sum = [0, 0, 0]
    for (let i = 0; i < px.length; i += 4) {
      const w = px[i + 3]!
      a += w
      for (let c = 0; c < 3; c++) sum[c]! += px[i + c]! * w
    }
    if (a === 0) return [0, 0, 0]
    return [Math.round(sum[0]! / a), Math.round(sum[1]! / a), Math.round(sum[2]! / a)]
  }

  async sampleComposite(x: number, y: number): Promise<Uint8Array> {
    const reply = await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect: { x, y, w: 1, h: 1 } })
    return reply.bin
  }

  async exportAsset(
    format: ExportFormat,
    quality = 92,
    options: {
      readonly width?: number
      readonly height?: number
      readonly matte?: readonly [number, number, number]
      readonly convert_srgb?: boolean
      readonly embed_profile?: boolean
      readonly layer?: string
      readonly trim?: boolean
      readonly colors?: number
      readonly dither?: boolean
      readonly scale?: number
    } = {},
  ): Promise<AssetRef & { export_report?: CompatReport; empty?: boolean; x?: number; y?: number; width?: number; height?: number }> {
    const payload = { document_id: this.id, format, quality, convert_srgb: format !== 'psd', ...options }
    const reply = await call<AssetRef & { export_report?: CompatReport; empty?: boolean; x?: number; y?: number; width?: number; height?: number }>('document.export', payload, { idempotencyKey: newId('export') })
    return reply.result
  }

  get closed(): boolean {
    return this.#closed
  }

  #ensureOpen(): void {
    if (this.#closed) throw new DocumentClosed(this.id)
  }

  own(release: () => void): void {
    this.#owned.defer(release)
  }

  close(notifyWorker = true): void {
    if (this.#closed) return
    this.#closed = true
    this.#owned.dispose()
    if (this.#thumbTimer) clearTimeout(this.#thumbTimer)
    if (this.#channelsTimer) clearTimeout(this.#channelsTimer)
    this.#thumbTimer = null
    this.#channelsTimer = null
    this.#thumbWanted.clear()
    const id = this.id
    if (notifyWorker) void this.#queue.then(() => call('document.close', { document_id: id })).catch(() => undefined)
    this.display.destroy()
  }
}

export async function proofProfiles(): Promise<{ profiles: ProofProfile[]; working: string }> {
  const reply = await call<{ profiles: ProofProfile[]; working: string }>('proof.profiles', {})
  return reply.result
}
