import type { EditOp } from '../model/ops.ts'
import { completeReceipt } from '../model/receiptCompletion.ts'
import { leaseBacked, settleLostCommit, type LostCommitOutcome, type RequestStatus, type RetryResult } from '../model/lostCommit.ts'
import type { PartialReceipt, Receipt, Snapshot } from '../model/types.ts'
import { perf } from '../platform/perf.ts'
import { call, newId, RpcError, workerExited } from '../platform/rpc.ts'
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

type Transaction = ReturnType<typeof buildTransaction>

interface LostCommit {
  readonly label: string
  readonly transaction: Transaction | null
  readonly bin?: Uint8Array
  readonly resend: boolean
}

const DRAIN_MS = 5000

const REFUSED: ReadonlySet<string> = new Set(['REVISION_CONFLICT', 'IDEMPOTENCY_CONFLICT', 'INVALID_ARGUMENT', 'NOT_FOUND', 'PERMISSION_DENIED', 'UNSUPPORTED'])

function lostWorker(error: unknown, documentId: string): boolean {
  return workerExited(error) || (error instanceof RpcError && error.code === 'NOT_FOUND' && error.reason === `document ${documentId} not found`)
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
  #lost: LostCommit[] = []
  #workerLost = false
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
      try {
        this.#ensureOpen()
      } catch (error) {
        if (this.#workerLost && !options.preview) this.#lost.push({ label, transaction: null, resend: false })
        throw error
      }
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
          if (lostWorker(error, host.id)) {
            this.#workerLost = true
            if (!options.preview) this.#lost.push({ label, transaction, resend: !leaseBacked(operations), ...(options.bin ? { bin: options.bin } : {}) })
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

  async settleLost(from: CommitQueue): Promise<SettledLost[]> {
    from.#workerLost = true
    await Promise.race([from.#queue, new Promise((resolve) => setTimeout(resolve, DRAIN_MS))])
    const lost = from.#lost
    from.#lost = []
    const settled: SettledLost[] = []
    for (const one of lost) {
      const transaction = one.transaction
      const outcome = await settleLostCommit(
        {
          status: async () =>
            transaction ? (await call<{ status: RequestStatus }>('request.status', { idempotency_key: transaction.transaction_id })).result.status : 'unknown',
          retry: () => (transaction ? this.#retry(one, transaction) : Promise.resolve<RetryResult>('refused')),
          wait: (ms) => new Promise((resolve) => setTimeout(resolve, ms)),
        },
        { sent: transaction !== null, resend: one.resend },
      )
      console.log(`[recovery] interrupted edit ${transaction?.transaction_id ?? '(not sent)'} ${one.label} ${outcome}`)
      settled.push({ label: one.label, outcome })
    }
    return settled
  }

  #retry(lost: LostCommit, transaction: Transaction): Promise<RetryResult> {
    const host = this.#host
    return this.enqueue(async () => {
      this.#ensureOpen()
      const resent = { ...transaction, document_id: host.id }
      try {
        const reply = await call<Receipt | PartialReceipt>(
          'edit.commit',
          { document_id: host.id, transaction: resent },
          { ...(lost.bin ? { bin: lost.bin } : {}), idempotencyKey: transaction.transaction_id, traceId: transaction.transaction_id },
        )
        const receipt = await this.#whole(reply.result)
        this.#lastCommit = { label: lost.label, tx: receipt.transaction_id }
        await this.#receipt.apply(receipt)
        return 'applied'
      } catch (error) {
        if (error instanceof RpcError && REFUSED.has(error.code)) return 'refused'
        throw error
      }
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
