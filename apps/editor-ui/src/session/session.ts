import type { DisplayBackend, DisplayFactory } from '../model/display.ts'
import type { AssetRef } from './assets.ts'
import { perf } from '../platform/perf.ts'
import { call, newId } from '../platform/rpc.ts'
import type { EditOp } from '../model/ops.ts'
import { displayProgram, effectLayers, isAdjustment, isGroup, ownsPixels, parseEffectId, QUICK_MASK_LAYER } from '../model/layerTree.ts'
import type { DisplaySpace, ProfilePolicy, ProfileProbe, ProfileReport } from '../model/colorProfile.ts'
import { type CmykProof, LUT_SIZE, lutFromWire, type ProofLut, type ProofProfile } from '../model/proofLut.ts'
import { type Adjustment, type ChannelInfo, type CompatReport, type ExportFormat, type HistoryEntry, type LayerNode, type Receipt, type Rect, type Snapshot, type WireColorStop } from '../model/types.ts'
import { type Thumb, MASK_VIEW, type TileRead } from './sessionUtil.ts'
import { buildTransaction } from './transaction.ts'
import { Disposer } from '../platform/dispose.ts'
import { pageBytes, type TileReply, tileData } from '../model/tileReply.ts'
import type { HistoryMemory, HistorySourceRef } from '../model/memory.ts'
import type { DocSource } from '../model/saveTarget.ts'
import { ChannelView, type ColorChannel } from './channels.ts'
import { SessionHistory } from './history.ts'
import { ReceiptApplier } from './receipt.ts'
import { SessionThumbs } from './thumbs.ts'
import { verifyComposite, verifyPreview } from './verify.ts'

const GHOST = '::outside'

export class DocumentClosed extends Error {
  constructor(id: string) {
    super(`document ${id} is closed`)
  }
}

export type { Thumb } from './sessionUtil.ts'
export type { ColorChannel } from './channels.ts'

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

export interface SelectionMask {
  readonly rect: Rect
  readonly bytes: Uint8Array
  readonly generation: number
}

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
  readonly #history = new SessionHistory(this)
  readonly #thumbs = new SessionThumbs(this)
  readonly #channels = new ChannelView(this)
  readonly #receipt = new ReceiptApplier(this, {
    thumbs: this.#thumbs,
    pushLayers: () => this.#pushLayers(),
    slotNodes: () => this.#slotNodes,
    invalidateEffects: () => this.#invalidateEffects(),
    newDisplay: () => {
      this.display = this.#createDisplay()
      this.#attachLoader()
    },
    readPixels: (id, rect, level) => this.#readPixels(id, rect, level),
    readTiles: (method, payload, bpp) => this.#readTiles(method, payload, bpp),
    activeChannel: () => this.#channels.active,
  })
  reshapeShift: readonly [number, number] | null = null
  maskTarget = false
  view: View = { zoom: 1, panX: 0, panY: 0, rotation: 0 }
  fitted = false
  #queue: Promise<unknown> = Promise.resolve()
  #listeners = new Set<() => void>()
  #closed = false
  readonly #owned = new Disposer()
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

  get history(): HistoryEntry[] {
    return this.#history.history
  }

  get snapshots(): Array<{ readonly index: number; readonly name: string }> {
    return this.#history.snapshots
  }

  get historyCursor(): number {
    return this.#history.historyCursor
  }

  get historyView(): { entries: HistoryEntry[]; cursor: number } {
    return this.#history.historyView
  }

  get historySource(): number {
    return this.#history.historySource
  }

  get historySnapshotSource(): number | null {
    return this.#history.historySnapshotSource
  }

  get historyMemory(): HistoryMemory | null {
    return this.#history.historyMemory
  }

  historySourceId(layerId: string): { id: string; step: number; snapshot: number | null } {
    return this.#history.sourceId(layerId)
  }

  setHistorySource(source: HistorySourceRef): Promise<void> {
    return this.#history.setSource(source)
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

  get modified(): boolean {
    return this.#history.modified
  }

  savePoint(): string {
    return this.#history.savePoint()
  }

  markSaved(at?: string): void {
    this.#history.markSaved(at)
  }

  keepModified(modified: boolean): void {
    this.#history.keepModified(modified)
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
      await session.#receipt.loadAll()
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
    if (this.#channels.active) this.setChannelTarget(null)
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
    const quick = this.#channels.appendTo(program)
    this.display.setLayers(program, quick ? QUICK_MASK_LAYER : this.activeLayerId)
    this.display.setColor(this.snapshot.color?.profile ?? null)
  }

  get channels(): readonly ChannelInfo[] {
    return this.#channels.channels
  }

  get quickMask(): ChannelInfo | null {
    return this.#channels.quickMask
  }

  get overlayChannel(): ChannelInfo | null {
    return this.#channels.overlayChannel
  }

  get channelSolo(): boolean {
    return this.#channels.channelSolo
  }

  get colorChannel(): ColorChannel | null {
    return this.#channels.colorChannel
  }

  previewDuotone(stops: readonly WireColorStop[] | null): void {
    this.#channels.previewDuotone(stops)
    this.#pushLayers()
    this.onRedraw()
  }

  setChannelSolo(solo: boolean): void {
    if (!this.#channels.setChannelSolo(solo)) return
    this.#pushLayers()
    this.changed()
  }

  get channelTarget(): string | null {
    return this.#channels.channelTarget
  }

  setChannelTarget(id: string | null): void {
    if (!this.#channels.setChannelTarget(id)) return
    this.maskTarget = false
    this.#receipt.forgetMask(QUICK_MASK_LAYER)
    this.display.release(QUICK_MASK_LAYER)
    this.#channels.hideQuickMask()
    this.#pushLayers()
    this.changed()
    void this.#receipt.reloadMasks().then(() => {
      this.#pushLayers()
      this.changed()
    })
  }

  get canReselect(): boolean {
    return this.#channels.canReselect
  }

  get thumbs(): Map<string, Thumb> {
    return this.#thumbs.thumbs
  }

  get maskThumbs(): Map<string, Thumb> {
    return this.#thumbs.maskThumbs
  }

  get channelThumbs(): Map<string, Thumb> {
    return this.#thumbs.channelThumbs
  }

  get colorThumbs(): { rgb: Thumb; r: Thumb; g: Thumb; b: Thumb } | null {
    return this.#thumbs.colorThumbs
  }

  requestChannelThumbs(): void {
    this.#thumbs.requestChannels()
  }

  commit(label: string, operations: EditOp[], options: CommitOptions = {}): Promise<Receipt> {
    if (options.localLayer) this.#receipt.queueLocal(options.localLayer)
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
      await this.#receipt.apply(reply.result, options)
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
      await this.#receipt.apply(reply.result)
      return reply.result
    }
    const next = this.#queue.then(run, run)
    this.#queue = next.catch(() => undefined)
    return next
  }

  async verifyComposite(): Promise<number> {
    return verifyComposite(this)
  }

  async verifyPreview(layer: string, label: string, preview: { rect: Rect; rgba: Uint8Array }): Promise<void> {
    return verifyPreview(this, layer, label, preview)
  }

  replaceDisplay(factory: DisplayFactory): Promise<void> {
    const run = async () => {
      if (this.#closed) return
      const t0 = performance.now()
      const old = this.display
      this.#factory = factory
      this.display = this.#createDisplay()
      this.#attachLoader()
      this.#history.forgetPseudo()
      this.#ghosts.clear()
      this.#effects = new Set()
      this.#channels.forgetShown()
      try {
        await this.#receipt.loadAll()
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

  refreshHistory(): Promise<void> {
    return this.#history.refresh()
  }

  takeSnapshot(): Promise<void> {
    return this.#history.takeSnapshot()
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
    this.#thumbs.stop()
    const id = this.id
    if (notifyWorker) void this.#queue.then(() => call('document.close', { document_id: id })).catch(() => undefined)
    this.display.destroy()
  }
}

export async function proofProfiles(): Promise<{ profiles: ProofProfile[]; working: string }> {
  const reply = await call<{ profiles: ProofProfile[]; working: string }>('proof.profiles', {})
  return reply.result
}
