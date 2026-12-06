import type { EditOp } from '../model/ops.ts'
import { completeReceipt } from '../model/receiptCompletion.ts'
import { settleLostCommit, type LostCommitOutcome, type RequestStatus } from '../model/lostCommit.ts'
import type { PartialReceipt, Receipt, Snapshot } from '../model/types.ts'
import { perf } from '../platform/perf.ts'
import { call, newId, workerExited } from '../platform/rpc.ts'
import type { ColorChannel } from './channels.ts'
import type { ReceiptApplier } from './receipt.ts'
import type { CommitOptions } from './session.ts'
import { buildTransaction } from './transaction.ts'

export interface JobProgress {
  readonly running: boolean
  readonly progress?: number
  readonly stage?: string
  readonly transaction_id?: string
}

export interface SettledLost {
  readonly label: string
  readonly outcome: LostCommitOutcome
}

interface LostCommit {
  readonly label: string
  readonly operations: EditOp[]
  readonly transactionId: string
  readonly revision: number
  readonly bin?: Uint8Array
}

export interface QueueHost {
  readonly id: string
  readonly snapshot: Snapshot
  readonly colorChannel: ColorChannel | null
}

export class CommitQueue {
  #queue: Promise<unknown> = Promise.resolve()
  #running: string | null = null
  #lastCommit: { readonly label: string; readonly tx: string } | null = null
  #lost: LostCommit | null = null
  readonly #host: QueueHost
  readonly #receipt: ReceiptApplier
  readonly #ensureOpen: () => void

  constructor(host: QueueHost, receipt: ReceiptApplier, ensureOpen: () => void) {
    this.#host = host
    this.#receipt = receipt
    this.#ensureOpen = ensureOpen
  }

  get tail(): Promise<unknown> {
    return this.#queue
  }

  enqueue<T>(run: () => Promise<T>): Promise<T> {
    const next = this.#queue.then(run, run)
    this.#queue = next.catch(() => undefined)
    return next
  }

  chain(run: () => Promise<unknown>): void {
    this.#queue = this.#queue.then(run, run).catch(() => undefined)
  }

  commit(label: string, operations: EditOp[], options: CommitOptions): Promise<Receipt> {
    if (options.localLayer) this.#receipt.queueLocal(options.localLayer)
    const host = this.#host
    const run = async () => {
      this.#ensureOpen()
      const t0 = performance.now()
      const amend = options.amend && this.#lastCommit?.label === label ? this.#lastCommit.tx : undefined
      const transaction = buildTransaction({
        documentId: host.id,
        revision: host.snapshot.revision,
        label,
        operations,
        ...(amend ? { amend } : {}),
        ...(options.preview ? { preview: true } : {}),
        ...(host.colorChannel ? { channel: host.colorChannel } : {}),
      })
      if (options.cancellable) this.#running = transaction.transaction_id
      const reply = await call<Receipt | PartialReceipt>(
        'edit.commit',
        { document_id: host.id, transaction },
        { bin: options.bin, idempotencyKey: transaction.transaction_id, traceId: transaction.transaction_id },
      )
        .catch((error: unknown) => {
          if (workerExited(error) && !options.preview && !amend) {
            this.#lost ??= { label, operations, transactionId: transaction.transaction_id, revision: transaction.expected_revision, ...(options.bin ? { bin: options.bin } : {}) }
          }
          throw error
        })
        .finally(() => {
          if (this.#running === transaction.transaction_id) this.#running = null
        })
      const receipt = await this.#whole(reply.result)
      this.#lastCommit = { label, tx: receipt.transaction_id }
      await this.#receipt.apply(receipt, options)
      perf.span('edit', label, performance.now() - t0, { workerMs: reply.workerMs, rpcMs: reply.totalMs })
      return receipt
    }
    return this.enqueue(run)
  }

  async settleLost(from: CommitQueue): Promise<SettledLost | null> {
    const lost = from.#lost
    if (!lost) return null
    const outcome = await settleLostCommit({
      status: async () => (await call<{ status: RequestStatus }>('request.status', { idempotency_key: lost.transactionId })).result.status,
      retry: async () => {
        await this.#retry(lost)
      },
    })
    console.log(`[recovery] interrupted edit ${lost.transactionId} ${outcome}`)
    return { label: lost.label, outcome }
  }

  #retry(lost: LostCommit): Promise<Receipt> {
    const host = this.#host
    return this.enqueue(async () => {
      this.#ensureOpen()
      const transaction = buildTransaction({ documentId: host.id, revision: lost.revision, label: lost.label, operations: lost.operations, transactionId: lost.transactionId })
      const reply = await call<Receipt | PartialReceipt>(
        'edit.commit',
        { document_id: host.id, transaction },
        { ...(lost.bin ? { bin: lost.bin } : {}), idempotencyKey: lost.transactionId, traceId: lost.transactionId },
      )
      const receipt = await this.#whole(reply.result)
      this.#lastCommit = { label: lost.label, tx: receipt.transaction_id }
      await this.#receipt.apply(receipt)
      return receipt
    })
  }

  #whole(r: Receipt | PartialReceipt): Promise<Receipt> {
    return completeReceipt(r, async () => (await call<Snapshot>('document.snapshot', { document_id: this.#host.id })).result)
  }

  idle(): Promise<void> {
    return this.#queue.then(() => undefined)
  }

  cancelRunning(): boolean {
    const tx = this.#running
    if (!tx) return false
    this.#running = null
    void call<{ cancelled: boolean }>('job.cancel', { transaction_id: tx }).catch(() => undefined)
    return true
  }

  async progress(): Promise<JobProgress | null> {
    const tx = this.#running
    if (!tx) return null
    const reply = await call<JobProgress>('job.progress', {})
    return reply.result.running && reply.result.transaction_id === tx ? reply.result : null
  }

  run(method: 'edit.undo' | 'edit.redo' | 'edit.preview.drop', extra: Record<string, string> = {}, ready = () => true): Promise<Receipt | null> {
    const host = this.#host
    return this.enqueue(async () => {
      this.#ensureOpen()
      if (!ready()) return null
      const payload = { document_id: host.id, expected_revision: host.snapshot.revision, ...extra }
      const reply = await call<Receipt | PartialReceipt>(method, payload, { idempotencyKey: newId(method) })
      const receipt = await this.#whole(reply.result)
      await this.#receipt.apply(receipt)
      return receipt
    })
  }
}
