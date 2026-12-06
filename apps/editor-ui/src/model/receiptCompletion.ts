import type { PartialReceipt, Receipt, Snapshot } from './types.ts'

export function isPartialReceipt(r: Receipt | PartialReceipt): r is PartialReceipt {
  return r.partial === true && !('snapshot' in r && r.snapshot)
}

export async function completeReceipt(r: Receipt | PartialReceipt, read: () => Promise<Snapshot>): Promise<Receipt> {
  if (!isPartialReceipt(r)) return r
  const snapshot = await read()
  return {
    transaction_id: r.transaction_id,
    revision: r.revision,
    ...(r.journal_id ? { journal_id: r.journal_id } : {}),
    affected: { objects: [], created: [], deleted: [], structure: true, rects: [] },
    snapshot,
    partial: true,
  }
}
