import type { EditOp } from '../model/ops.ts'
import { completeReceipt } from '../model/receiptCompletion.ts'
import { leaseBacked, settleLostCommit, type LostCommitOutcome, type RequestStatus, type RetryResult } from '../model/lostCommit.ts'
import type { PartialReceipt, Receipt, Snapshot } from '../model/types.ts'
import { perf } from '../platform/perf.ts'
import { call, callRaw, newId, RpcError, workerExited } from '../platform/rpc.ts'
import { releaseAsset, uploadFile, type AssetRef, type AssetSource } from './assets.ts'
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

// A commit kept exactly as it was first sent: the transaction without its document_id, serialised once (`tail`
// is that JSON without its opening brace), its binary part as an immutable Blob, and the files behind its content
// addresses. Sent again, only the document id changes (to the recovered document's), and the worker leaves the
// target out of the request digest (docs/native.md §6.120).
interface Frozen {
  readonly key: string
  readonly tail: string
  readonly bin: Blob | null
  readonly sources: readonly AssetSource[]
}

// An edit the worker restart interrupted. `sent` is null for one that was still waiting in the queue: it is built
// on the recovered document when its turn comes, and only if everything before it is known to be in place.
interface LostCommit {
  readonly label: string
  readonly sent: Frozen | null
  readonly operations: EditOp[]
  readonly options: CommitOptions
  readonly channel: ColorChannel | null
  readonly resend: boolean
}

// Thrown for an edit that reached the head of the queue after the worker was lost: it waits for the restart,
// which applies it or says why not.
export class WaitingForRestart extends Error {
  constructor(label: string) {
    super(`“${label}” waits for the image engine to restart`)
  }
}

const DRAIN_MS = 5000

const REFUSED: ReadonlySet<string> = new Set(['REVISION_CONFLICT', 'IDEMPOTENCY_CONFLICT', 'INVALID_ARGUMENT', 'NOT_FOUND', 'PERMISSION_DENIED', 'UNSUPPORTED'])

function lostWorker(error: unknown, documentId: string): boolean {
  return workerExited(error) || (error instanceof RpcError && error.code === 'NOT_FOUND' && error.reason === `document ${documentId} not found`)
}

function contentBacked(operations: readonly EditOp[]): number {
  let n = 0
  for (const o of operations) if (o.args && typeof o.args === 'object' && 'asset_sha256' in o.args) n += 1
  return n
}

// Whether an edit can be sent again after a restart: nothing in it names a lease of the old worker, and every
// content address has its file.
function resendable(operations: readonly EditOp[], options: CommitOptions): boolean {
  return !leaseBacked(operations) && contentBacked(operations) <= (options.sources?.length ?? 0)
}

function frozenPayload(documentId: string, frozen: Frozen): string {
  const id = JSON.stringify(documentId)
  return `{"document_id":${id},"transaction":{"document_id":${id},${frozen.tail}}`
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
  // Set once a recovered session took the lost edits over: an edit that reaches this queue after that has nowhere
  // to go and is refused outright.
  #handedOver = false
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
    // The channel the edit was made for is fixed now, not when its turn comes.
    const channel = this.#host.colorChannel
    return this.enqueue(() => this.#commitNow(label, operations, options, channel))
  }

  async #commitNow(label: string, operations: EditOp[], options: CommitOptions, channel: ColorChannel | null): Promise<Receipt> {
    const host = this.#host
    if (this.#handedOver) throw new Error(`“${label}” was not applied because the image engine restarted; do it again`)
    // Once the worker is lost the queue is frozen at the lost edit: what comes after it is not sent to a worker
    // that may be gone, nor built on a revision that may not hold; the restart decides it.
    if (this.#workerLost) {
      if (!options.preview) this.#lost.push({ label, sent: null, operations, options, channel, resend: resendable(operations, options) })
      throw new WaitingForRestart(label)
    }
    this.#ensureOpen()
    const t0 = performance.now()
    const amend = options.amend && this.#lastCommit?.label === label ? this.#lastCommit.tx : undefined
    const transaction: Record<string, unknown> = buildTransaction({
      documentId: host.id,
      revision: host.snapshot.revision,
      label,
      operations,
      ...(amend ? { amend } : {}),
      ...(options.preview ? { preview: true } : {}),
      ...(channel ? { channel } : {}),
    })
    const key = transaction.transaction_id as string
    delete transaction.document_id
    const frozen: Frozen = {
      key,
      tail: JSON.stringify(transaction).slice(1),
      bin: options.bin && !options.preview ? new Blob([options.bin as Uint8Array<ArrayBuffer>]) : null,
      sources: options.sources ?? [],
    }
    if (options.cancellable) this.#running = frozen.key
    const reply = await callRaw<Receipt | PartialReceipt>('edit.commit', frozenPayload(host.id, frozen), {
      ...(options.bin ? { bin: options.bin } : {}),
      idempotencyKey: frozen.key,
      traceId: frozen.key,
    })
      .catch((error: unknown) => {
        this.#lostAfterSend(error, { label, sent: frozen, operations, options, channel, resend: resendable(operations, options) })
        throw error
      })
      .finally(() => {
        if (this.#running === frozen.key) this.#running = null
      })
    try {
      const receipt = await this.#whole(reply.result)
      this.#lastCommit = { label, tx: receipt.transaction_id }
      await this.#receipt.apply(receipt, options)
      perf.span('edit', label, performance.now() - t0, { workerMs: reply.workerMs, rpcMs: reply.totalMs })
      return receipt
    } catch (error) {
      // The worker answered, so the edit is in its journal; the worker exiting while the receipt is completed or
      // applied leaves it to the restart, by the key it was sent with, never built and sent again.
      this.#lostAfterSend(error, { label, sent: frozen, operations, options, channel, resend: resendable(operations, options) })
      throw error
    }
  }

  // Keeps an edit that reached the worker, with the exact bytes and key it was sent with, for the recovery after
  // the worker exited under it.
  #lostAfterSend(error: unknown, lost: LostCommit): void {
    if (!lostWorker(error, this.#host.id)) return
    this.#workerLost = true
    if (!lost.options.preview && !this.#handedOver) this.#lost.push(lost)
  }

  // Takes over the edits the old session's worker restart interrupted. The hand-over is one task on this queue,
  // enqueued before anything else can be: a new edit waits until each interrupted one is settled in order.
  settleLost(from: CommitQueue): Promise<SettledLost[]> {
    from.#workerLost = true
    return this.enqueue(async () => {
      await Promise.race([from.#queue, new Promise((resolve) => setTimeout(resolve, DRAIN_MS))])
      const lost = from.#lost
      from.#lost = []
      from.#handedOver = true
      return this.#settle(lost)
    })
  }

  // Settles the interrupted edits in order. When the worker exits again on the way, the edit being settled and every
  // one after it stay lost on this queue, exactly as they were, for the recovery after that restart; they are not
  // reported here.
  async #settle(lost: readonly LostCommit[]): Promise<SettledLost[]> {
    const settled: SettledLost[] = []
    // Whether everything before the next edit is known to be exactly as the user left it.
    let inPlace = true
    for (const [index, one] of lost.entries()) {
      let outcome: LostCommitOutcome
      const sent = one.sent
      if (sent) {
        outcome = await settleLostCommit(
          {
            status: async () => (await call<{ status: RequestStatus }>('request.status', { idempotency_key: sent.key })).result.status,
            retry: () => this.#resend(one, sent),
            wait: (ms) => new Promise((resolve) => setTimeout(resolve, ms)),
            exited: (error) => lostWorker(error, this.#host.id),
          },
          { sent: true, resend: one.resend },
        )
      } else if (!inPlace) {
        outcome = 'blocked'
      } else if (!one.resend) {
        outcome = 'not re-applied'
      } else {
        // Its files go to the new worker first, as for a re-send; then it is built on the recovered document.
        outcome = await this.#withSources(one.options.sources ?? [], () => this.#commitNow(one.label, one.operations, one.options, one.channel)).then(
          (done) => (done === 'refused' ? 'not re-applied' : 'applied after restart'),
          (error: unknown): LostCommitOutcome =>
            error instanceof WaitingForRestart || lostWorker(error, this.#host.id)
              ? 'interrupted'
              : error instanceof RpcError && REFUSED.has(error.code)
                ? 'not applied'
                : 'lost',
        )
      }
      if (outcome === 'interrupted') {
        this.#workerLost = true
        // A send that reached the worker already put itself back, with the exact bytes it sent; the rest go after it
        // and ahead of anything else lost on this queue.
        const kept = this.#lost.filter((l) => l.operations === one.operations)
        const others = this.#lost.filter((l) => l.operations !== one.operations)
        this.#lost = [...kept, ...lost.slice(kept.length > 0 ? index + 1 : index), ...others]
        console.log(`[recovery] interrupted again at ${one.label}; ${lost.length - index} edit(s) wait for the next restart`)
        break
      }
      inPlace = inPlace && (outcome === 'kept' || outcome === 'applied again' || outcome === 'applied after restart')
      console.log(`[recovery] interrupted edit ${sent?.key ?? '(not sent)'} ${one.label} ${outcome}`)
      settled.push({ label: one.label, outcome })
    }
    return settled
  }

  // Uploads the files behind content addresses to the current worker, each checked against the size and SHA-256 the
  // edit names, then runs `send`; 'refused' when a file can no longer be read or is not the same file. A failure
  // after the uploads is `send`'s own.
  async #withSources<T>(sources: readonly AssetSource[], send: () => Promise<T>): Promise<T | 'refused'> {
    const leases: AssetRef[] = []
    try {
      try {
        for (const source of sources) {
          const ref = await uploadFile(source.file)
          leases.push(ref)
          if (ref.sha256 !== source.sha256 || ref.size !== source.size) return 'refused'
        }
      } catch (error) {
        if (error instanceof DOMException || error instanceof TypeError) return 'refused'
        throw error
      }
      return await send()
    } finally {
      for (const ref of leases) releaseAsset(ref)
    }
  }

  async #resend(lost: LostCommit, frozen: Frozen): Promise<RetryResult> {
    const host = this.#host
    this.#ensureOpen()
    let bin: Uint8Array | null = null
    try {
      bin = frozen.bin ? new Uint8Array(await frozen.bin.arrayBuffer()) : null
    } catch {
      return 'refused'
    }
    try {
      return await this.#withSources(frozen.sources, async () => {
        const reply = await callRaw<Receipt | PartialReceipt>('edit.commit', frozenPayload(host.id, frozen), {
          ...(bin ? { bin } : {}),
          idempotencyKey: frozen.key,
          traceId: frozen.key,
        })
        const receipt = await this.#whole(reply.result)
        this.#lastCommit = { label: lost.label, tx: receipt.transaction_id }
        await this.#receipt.apply(receipt)
        return 'applied' as const
      })
    } catch (error) {
      // Only an answer from the worker says it was not applied; a transport failure after the send is reported as
      // not confirmed, never as not applied. A worker that no longer knows the document has restarted under the
      // re-send: that is an interruption for the next recovery, not a refusal.
      if (lostWorker(error, host.id)) throw error
      if (error instanceof RpcError && REFUSED.has(error.code)) return 'refused'
      throw error
    }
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
