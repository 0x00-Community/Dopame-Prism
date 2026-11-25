import type { AssetRef } from '../session/assets.ts'
import type { EditOp } from '../model/ops.ts'
import { call, newId } from '../platform/rpc.ts'
import type { Receipt } from '../model/types.ts'

export class TempDoc {
  constructor(
    readonly id: string,
    public revision: number,
  ) {}

  async commit(label: string, operations: readonly EditOp[], bin?: Uint8Array): Promise<void> {
    const transaction = {
      schema_version: '1.0',
      transaction_id: newId('tx'),
      document_id: this.id,
      expected_revision: this.revision,
      origin: 'human',
      label,
      policy: { principal: 'user', scopes: ['document:write'], approved: true },
      operations,
    }
    const reply = await call<Receipt>('edit.commit', { document_id: this.id, transaction }, { idempotencyKey: transaction.transaction_id, ...(bin ? { bin } : {}) })
    this.revision = reply.result.revision
  }

  async export(format: string, options: Record<string, unknown>): Promise<AssetRef> {
    return (await call<AssetRef>('document.export', { document_id: this.id, format, ...options }, { idempotencyKey: newId('export') })).result
  }

  close(): Promise<unknown> {
    return call('document.close', { document_id: this.id }).catch(() => undefined)
  }
}

