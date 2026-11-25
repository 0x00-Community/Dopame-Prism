import type { EditOp } from '../model/ops.ts'
import { newId } from '../platform/rpc.ts'

export interface TransactionInput {
  readonly documentId: string
  readonly revision: number
  readonly label: string
  readonly operations: readonly EditOp[]
  readonly origin?: 'human' | 'agent'
  readonly amend?: string
  readonly preview?: boolean
  readonly channel?: string
}

export function buildTransaction(t: TransactionInput) {
  return {
    schema_version: '1.0',
    transaction_id: newId('tx'),
    document_id: t.documentId,
    expected_revision: t.revision,
    origin: t.origin ?? 'human',
    label: t.label,
    policy: { principal: 'user', scopes: ['document:write'], approved: true },
    operations: t.operations,
    ...(t.amend ? { amend: t.amend } : {}),
    ...(t.preview ? { preview: true } : {}),
    ...(t.channel ? { channel: t.channel } : {}),
  }
}
