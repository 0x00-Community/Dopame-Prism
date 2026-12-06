import type { EditOp } from '../model/ops.ts'
import { newId } from '../platform/rpc.ts'

export interface TransactionInput {
  readonly documentId: string
  readonly revision: number
  readonly label: string
  readonly operations: readonly EditOp[]
  readonly amend?: string
  readonly preview?: boolean
  readonly channel?: string
  readonly transactionId?: string
}

export function buildTransaction(t: TransactionInput) {
  return {
    schema_version: '1.0',
    transaction_id: t.transactionId ?? newId('tx'),
    document_id: t.documentId,
    expected_revision: t.revision,
    label: t.label,
    operations: t.operations,
    ...(t.amend ? { amend: t.amend } : {}),
    ...(t.preview ? { preview: true } : {}),
    ...(t.channel ? { channel: t.channel } : {}),
  }
}
