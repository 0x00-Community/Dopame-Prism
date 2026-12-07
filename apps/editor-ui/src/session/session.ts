import type { DisplayBackend, DisplayFactory } from '../model/display.ts'
import type { AssetRef, AssetSource } from './assets.ts'
import { perf } from '../platform/perf.ts'
import { call, newId } from '../platform/rpc.ts'
import type { EditOp } from '../model/ops.ts'
import { isAdjustment, isGroup, parseEffectId, QUICK_MASK_LAYER } from '../model/layerTree.ts'
import type { DisplaySpace, ProfilePolicy, ProfileProbe, ProfileReport } from '../model/colorProfile.ts'
import type { CmykProof, ProofLut, ProofProfile } from '../model/proofLut.ts'
import { type Adjustment, type ChannelInfo, type CompatReport, type ExportFormat, type HistoryEntry, type LayerNode, type PrecisionNote, type Receipt, type Rect, type Snapshot, type WireColorStop } from '../model/types.ts'
import { GHOST, type Thumb, MASK_VIEW, type TileRead } from './sessionUtil.ts'
import { Disposer } from '../platform/dispose.ts'
import { pageBytes, type TileReply, tileData } from '../model/tileReply.ts'
import type { HistoryMemory, HistorySourceRef } from '../model/memory.ts'
import { DocumentBinding } from './binding.ts'
import type { RawWire } from '../model/rawLayout.ts'
import { ChannelView, type ColorChannel } from './channels.ts'
import { SessionProgram } from './displayProgram.ts'
import { SessionHistory } from './history.ts'
import { SessionPreview } from './preview.ts'
import { CommitQueue, type JobProgress, type SettledLost } from './queue.ts'
import { ReceiptApplier } from './receipt.ts'
import { SessionThumbs } from './thumbs.ts'
import { type ExportOptions, type ExportResult, exportAsset, layersAt, proofLut, sampleArea, wholeSnapshot } from './reads.ts'
import { verifyComposite, verifyPreview } from './verify.ts'
import type { SessionEnv } from './sessionEnv.ts'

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
  readonly sources?: readonly AssetSource[]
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
  readonly id: string
  readonly binding: DocumentBinding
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
    pushLayers: () => this.#program.push(),
    slotNodes: () => this.#slotNodes,
    invalidateEffects: () => this.#program.invalidateEffects(),
    newDisplay: () => {
      this.display = this.#createDisplay()
      this.#attachLoader()
    },
    readPixels: (id, rect, level) => this.#readPixels(id, rect, level),
    readTiles: (method, payload, bpp) => this.#readTiles(method, payload, bpp),
    activeChannel: () => this.#channels.active,
  })
  readonly #program = new SessionProgram(this, { channels: this.#channels, readPixels: (id, rect, level) => this.#readPixels(id, rect, level) })
  readonly #queue = new CommitQueue(this, this.#receipt, () => this.#ensureOpen())
  readonly #preview = new SessionPreview(this, this.#queue, () => this.#ensureOpen())
  reshapeShift: readonly [number, number] | null = null
  maskTarget = false
  filterMaskTarget = false
  view: View = { zoom: 1, panX: 0, panY: 0, rotation: 0 }
  fitted = false
  #listeners = new Set<() => void>()
  #closed = false
  readonly #owned = new Disposer()
  version = 0

  private constructor(env: SessionEnv, snapshot: Snapshot, binding = new DocumentBinding()) {
    this.id = snapshot.document_id
    this.binding = binding
    this.snapshot = snapshot
    this.#factory = env.display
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

  get historyBasePrecision(): readonly PrecisionNote[] {
    return this.#history.basePrecision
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

  maskView: string | null = null

  toggleMaskView(id: string | null): void {
    this.#program.toggleMaskView(id)
  }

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

  layersAt(x: number, y: number): Promise<string[]> {
    return layersAt(this, x, y)
  }

  prepareGhost(layerId: string): void {
    this.#program.prepareGhost(layerId)
  }

  setGhost(layerId: string, dx: number, dy: number): void {
    this.#program.setGhost(layerId, dx, dy)
  }

  clearGhosts(): void {
    this.#program.clearGhosts()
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

  #fullCanvas(): Rect {
    return { x: 0, y: 0, w: this.snapshot.width, h: this.snapshot.height }
  }

  static async create(env: SessionEnv, name: string, width: number, height: number, background: 'white' | 'transparent', profile = 'srgb'): Promise<DocumentSession> {
    const reply = await call<Snapshot>('document.create', { name, width, height, background, profile }, { idempotencyKey: newId('create') })
    return DocumentSession.#loaded(env, new DocumentSession(env, await wholeSnapshot(reply.result)))
  }

  static async #loaded(env: SessionEnv, session: DocumentSession, keepJournal = false): Promise<DocumentSession> {
    try {
      await session.#receipt.loadAll()
      await env.history.apply()
      await session.setHistorySource({ step: 0 })
      session.markSaved()
      return session
    } catch (error) {
      session.close(!keepJournal)
      throw error
    }
  }

  static async duplicate(env: SessionEnv, source: DocumentSession, name: string): Promise<DocumentSession> {
    await source.idle()
    const reply = await call<Snapshot>('document.duplicate', { document_id: source.id, name }, { idempotencyKey: newId('duplicate') })
    return DocumentSession.#loaded(env, new DocumentSession(env, await wholeSnapshot(reply.result)))
  }

  static async fromSnapshot(env: SessionEnv, snapshot: Snapshot, binding?: DocumentBinding): Promise<DocumentSession> {
    return DocumentSession.#loaded(env, new DocumentSession(env, snapshot, binding), true)
  }

  static async openAsset(
    env: SessionEnv,
    name: string,
    asset: AssetRef,
    policy: ProfilePolicy = 'keep',
    raw?: RawWire,
  ): Promise<{ session: DocumentSession; report: CompatReport | null; profile: ProfileReport | null }> {
    const payload = { name, ...(asset.sha256 ? { asset_sha256: asset.sha256, asset_size: asset.size } : { asset_id: asset.asset_id }), profile_policy: policy, ...(raw ? { raw } : {}) }
    const reply = await call<Snapshot & { import_report?: CompatReport; profile_report?: ProfileReport }>('document.open', payload, { idempotencyKey: newId('open') })
    const session = await DocumentSession.#loaded(env, new DocumentSession(env, await wholeSnapshot(reply.result)))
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

  previewAdjustment(id: string, adj: Adjustment | null): void {
    this.#program.previewAdjustment(id, adj)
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

  setActive(id: string, mask = false, filterMask = false): void {
    const node = this.snapshot.nodes.find((n) => n.id === id)
    if (!node) return
    if (this.#channels.active) this.setChannelTarget(null)
    this.filterMaskTarget = filterMask && !!node.smart?.mask
    this.maskTarget = this.filterMaskTarget || ((mask || isAdjustment(node)) && !!node.mask)
    this.activeLayerId = id
    this.selectedIds = new Set([id])
    this.#program.push()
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
    this.#program.push()
    this.onRedraw()
  }

  setChannelSolo(solo: boolean): void {
    if (!this.#channels.setChannelSolo(solo)) return
    this.#program.push()
    this.changed()
  }

  get channelTarget(): string | null {
    return this.#channels.channelTarget
  }

  setChannelTarget(id: string | null): void {
    if (!this.#channels.setChannelTarget(id)) return
    this.maskTarget = false
    this.filterMaskTarget = false
    this.#receipt.forgetMask(QUICK_MASK_LAYER)
    this.display.release(QUICK_MASK_LAYER)
    this.#channels.hideQuickMask()
    this.#program.push()
    this.changed()
    void this.#receipt.reloadMasks().then(() => {
      this.#program.push()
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

  get filterMaskThumbs(): Map<string, Thumb> {
    return this.#thumbs.filterMaskThumbs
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
    return this.#queue.commit(label, operations, options)
  }

  settleInterrupted(old: DocumentSession): Promise<SettledLost[]> {
    return this.#queue.settleLost(old.#queue)
  }

  idle(): Promise<void> {
    return this.#queue.idle()
  }

  cancelRunning(): boolean {
    return this.#queue.cancelRunning()
  }

  jobProgress(): Promise<JobProgress | null> {
    return this.#queue.progress()
  }

  commitPreview(label: string, operations: EditOp[], sig: string, options: CommitOptions = {}): Promise<void> {
    return this.#preview.commit(label, operations, sig, options)
  }

  dropPreview(): Promise<void> {
    return this.#preview.drop()
  }

  keepPreview(sig?: string): boolean {
    return this.#preview.keep(sig)
  }

  undo(): Promise<Receipt | null> {
    return this.#queue.run('edit.undo', {}, () => this.historyCursor > 0)
  }

  redo(): Promise<Receipt | null> {
    return this.#queue.run('edit.redo', {}, () => this.historyCursor < this.history.length)
  }

  async verifyComposite(): Promise<number> {
    return verifyComposite(this)
  }

  async verifyPreview(layer: string, label: string, preview: { rect: Rect; rgba: Uint8Array }): Promise<void> {
    return verifyPreview(this, layer, label, preview)
  }

  replaceDisplay(factory: DisplayFactory): Promise<void> {
    return this.#queue.enqueue(async () => {
      if (this.#closed) return
      const t0 = performance.now()
      const old = this.display
      this.#factory = factory
      this.display = this.#createDisplay()
      this.#attachLoader()
      this.#history.forgetPseudo()
      this.#program.forgetDisplay()
      this.#channels.forgetShown()
      try {
        await this.#receipt.loadAll()
        if (this.maskView) this.display.invalidate(`${this.maskView}${MASK_VIEW}`, this.#fullCanvas(), this.#fullCanvas())
      } finally {
        old.destroy()
      }
      perf.span('sync', 'display rebuilt', performance.now() - t0, { kind: this.display.kind, width: this.snapshot.width, height: this.snapshot.height })
      this.changed()
    })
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
    this.#program.invalidateEffects()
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

  async readPlanes(rect: Rect, layerId: string | null): Promise<Uint8Array> {
    const payload = { document_id: this.id, rect, depth: 16 }
    const reply = await call<{ rect: Rect }>(layerId ? 'layer.read' : 'composite.read', layerId ? { ...payload, layer_id: layerId } : payload)
    return reply.bin
  }

  async readEdges(rect: Rect): Promise<Uint8Array> {
    return (await call<{ rect: Rect }>('edges.read', { document_id: this.id, rect })).bin
  }

  proofLut(proof: CmykProof, display: DisplaySpace): Promise<{ lut: ProofLut; buildMs: number; name: string }> {
    return proofLut(this, proof, display)
  }

  async histogram(): Promise<{ r: number[]; g: number[]; b: number[]; l: number[] }> {
    const reply = await call<{ r: number[]; g: number[]; b: number[]; l: number[] }>('composite.histogram', { document_id: this.id })
    return reply.result
  }

  sampleArea(x: number, y: number, size: number, layer: string | null): Promise<[number, number, number]> {
    return sampleArea(this, x, y, size, layer)
  }

  async sampleComposite(x: number, y: number): Promise<Uint8Array> {
    const reply = await call<{ rect: Rect }>('composite.read', { document_id: this.id, rect: { x, y, w: 1, h: 1 } })
    return reply.bin
  }

  exportAsset(format: ExportFormat, quality = 92, options: ExportOptions = {}): Promise<ExportResult> {
    return exportAsset(this, format, quality, options)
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
    if (notifyWorker) void this.#queue.tail.then(() => call('document.close', { document_id: id })).catch(() => undefined)
    this.display.destroy()
  }
}

export async function proofProfiles(): Promise<{ profiles: ProofProfile[]; working: string }> {
  const reply = await call<{ profiles: ProofProfile[]; working: string }>('proof.profiles', {})
  return reply.result
}
