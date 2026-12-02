import type { EditOp } from '../model/ops.ts'
import type { HistoryEntry, Receipt } from '../model/types.ts'
import { call } from '../platform/rpc.ts'
import type { CommitQueue } from './queue.ts'
import type { CommitOptions } from './session.ts'

export interface PreviewHost {
  readonly id: string
  readonly history: HistoryEntry[]
  readonly historyCursor: number
  commit(label: string, operations: EditOp[], options: CommitOptions): Promise<Receipt>
  refreshHistory(): Promise<void>
}

export class SessionPreview {
  #preview: { readonly tx: string; readonly sig: string } | null = null
  readonly #host: PreviewHost
  readonly #queue: CommitQueue
  readonly #ensureOpen: () => void

  constructor(host: PreviewHost, queue: CommitQueue, ensureOpen: () => void) {
    this.#host = host
    this.#queue = queue
    this.#ensureOpen = ensureOpen
  }

  #onTop(): boolean {
    return !!this.#preview && this.#host.history[this.#host.historyCursor - 1]?.transaction_id === this.#preview.tx
  }

  async commit(label: string, operations: EditOp[], sig: string, options: CommitOptions): Promise<void> {
    const amend = !!options.amend && this.#onTop()
    if (!amend) await this.drop()
    await this.#host.commit(label, operations, { ...options, amend, preview: true })
    const top = this.#host.history[this.#host.historyCursor - 1]
    this.#preview = top ? { tx: top.transaction_id, sig } : null
  }

  async drop(): Promise<void> {
    const preview = this.#onTop() ? this.#preview : null
    this.#preview = null
    if (preview) await this.#queue.run('edit.preview.drop', { transaction_id: preview.tx })
  }

  keep(sig?: string): boolean {
    const preview = this.#preview
    const kept = !!preview && this.#onTop() && (sig === undefined || preview.sig === sig)
    if (!kept) return false
    this.#preview = null
    const host = this.#host
    this.#queue.chain(async () => {
      this.#ensureOpen()
      await call('edit.preview.keep', { document_id: host.id, transaction_id: preview.tx })
      await host.refreshHistory()
    })
    return true
  }
}
