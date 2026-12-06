import type { DisplayBackend } from '../model/display.ts'
import type { HistoryMemory, HistorySourceRef } from '../model/memory.ts'
import type { HistoryEntry, PrecisionNote, Rect, Snapshot } from '../model/types.ts'
import { call } from '../platform/rpc.ts'

export interface HistoryHost {
  readonly id: string
  readonly snapshot: Snapshot
  readonly display: DisplayBackend
  changed(): void
}

export class SessionHistory {
  history: HistoryEntry[] = []
  snapshots: Array<{ readonly index: number; readonly name: string }> = []
  historyCursor = 0
  historyView: { entries: HistoryEntry[]; cursor: number } = { entries: [], cursor: 0 }
  basePrecision: readonly PrecisionNote[] = []
  historySource = 0
  historySnapshotSource: number | null = null
  historyMemory: HistoryMemory | null = null
  #pseudo: string | null = null
  #savedAt: string | null = null
  readonly #host: HistoryHost

  constructor(host: HistoryHost) {
    this.#host = host
  }

  #fullCanvas(): Rect {
    return { x: 0, y: 0, w: this.#host.snapshot.width, h: this.#host.snapshot.height }
  }

  sourceId(layerId: string): { id: string; step: number; snapshot: number | null } {
    if (this.historySource > this.historyCursor) this.historySource = 0
    const step = this.historySource
    const snapshot = this.historySnapshotSource
    const id =
      snapshot !== null ? `${layerId}@s${snapshot}@snapshot` : `${layerId}@${step}@${step === 0 ? 'snapshot' : this.history[step - 1]!.transaction_id}`
    if (this.#pseudo !== id) {
      if (this.#pseudo) this.#host.display.release(this.#pseudo)
      this.#host.display.invalidate(id, this.#fullCanvas(), this.#fullCanvas())
    }
    this.#pseudo = id
    return { id, step, snapshot }
  }

  forgetPseudo(): void {
    this.#pseudo = null
  }

  async setSource(source: HistorySourceRef): Promise<void> {
    const arg = 'snapshot' in source ? { source_snapshot: source.snapshot } : { source_step: source.step }
    const reply = await call<{ source: HistorySourceRef | null; memory: HistoryMemory }>('history.configure', { document_id: this.#host.id, ...arg })
    this.#adoptSource(reply.result.source)
    this.historyMemory = reply.result.memory
    this.#host.changed()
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
    this.#host.changed()
  }

  keepModified(modified: boolean): void {
    this.#savedAt = modified ? '\u0000purged' : this.#stepKey()
    this.#host.changed()
  }

  async refresh(): Promise<void> {
    const reply = await call<{
      entries: HistoryEntry[]
      cursor: number
      snapshots?: Array<{ index: number; name: string }>
      preview?: { transaction_id: string; parked: HistoryEntry[] }
      source?: HistorySourceRef | null
      memory?: HistoryMemory
      base_precision?: PrecisionNote[]
    }>('history.list', { document_id: this.#host.id })
    const { entries, cursor, preview } = reply.result
    this.#adoptSource(reply.result.source ?? null)
    this.historyMemory = reply.result.memory ?? null
    this.basePrecision = reply.result.base_precision ?? []
    this.history = entries
    this.historyCursor = cursor
    this.historyView = preview ? { entries: [...entries.slice(0, cursor - 1), ...preview.parked], cursor: cursor - 1 } : { entries, cursor }
    this.snapshots = reply.result.snapshots ?? []
    this.#host.changed()
  }

  async takeSnapshot(): Promise<void> {
    const reply = await call<{ snapshots: Array<{ index: number; name: string }> }>('history.snapshot', { document_id: this.#host.id })
    this.snapshots = reply.result.snapshots
    this.#host.changed()
  }
}
