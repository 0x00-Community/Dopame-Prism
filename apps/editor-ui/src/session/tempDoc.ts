import { releaseAsset, saveAsset, uploadFile } from './assets.ts'
import type { ExportResult } from './reads.ts'
import type { DocumentSession } from './session.ts'
import { buildTransaction } from './transaction.ts'
import type { ProfilePolicy } from '../model/colorProfile.ts'
import type { EditOp } from '../model/ops.ts'
import { call, newId } from '../platform/rpc.ts'
import type { Receipt, Snapshot } from '../model/types.ts'

export class TempDoc {
  revision: number
  #closed = false

  private constructor(readonly snapshot: Snapshot) {
    this.revision = snapshot.revision
  }

  get id(): string {
    return this.snapshot.document_id
  }

  static async duplicate(source: DocumentSession, name = source.snapshot.name): Promise<TempDoc> {
    await source.idle()
    const reply = await call<Snapshot>('document.duplicate', { document_id: source.id, name }, { idempotencyKey: newId('duplicate') })
    return new TempDoc(reply.result)
  }

  static async openFile(file: File, name: string, policy: ProfilePolicy): Promise<TempDoc> {
    const upload = await uploadFile(file)
    try {
      const reply = await call<Snapshot>('document.open', { name, asset_id: upload.asset_id, profile_policy: policy }, { idempotencyKey: newId('open') })
      return new TempDoc(reply.result)
    } finally {
      releaseAsset(upload)
    }
  }

  static async use<T>(make: Promise<TempDoc>, work: (doc: TempDoc) => Promise<T>): Promise<T> {
    const doc = await make
    try {
      return await work(doc)
    } finally {
      await doc.close()
    }
  }

  async commit(label: string, operations: readonly EditOp[], bin?: Uint8Array): Promise<void> {
    const transaction = buildTransaction({ documentId: this.id, revision: this.revision, label, operations })
    const reply = await call<Receipt>('edit.commit', { document_id: this.id, transaction }, { idempotencyKey: transaction.transaction_id, ...(bin ? { bin } : {}) })
    this.revision = reply.result.revision
  }

  async export(format: string, options: Record<string, unknown>): Promise<ExportResult> {
    return (await call<ExportResult>('document.export', { document_id: this.id, format, ...options }, { idempotencyKey: newId('export') })).result
  }

  async exportTo(file: FileSystemFileHandle, format: string, options: Record<string, unknown>): Promise<ExportResult> {
    const asset = await this.export(format, options)
    try {
      await saveAsset(file, asset)
      return asset
    } finally {
      releaseAsset(asset)
    }
  }

  async close(): Promise<void> {
    if (this.#closed) return
    this.#closed = true
    await call('document.close', { document_id: this.id }).catch(() => undefined)
  }
}
