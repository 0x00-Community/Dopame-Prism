import { downloadAsset, type AssetRef } from '../session/assets.ts'
import type { EditOp } from '../model/ops.ts'
import { call, newId } from '../platform/rpc.ts'
import type { Receipt } from '../model/types.ts'

export async function pickFolder(): Promise<FileSystemDirectoryHandle | null> {
  const picker = (window as unknown as { showDirectoryPicker?: (o: unknown) => Promise<FileSystemDirectoryHandle> }).showDirectoryPicker
  if (!picker) throw new Error('showDirectoryPicker is not available')
  try {
    return await picker({ mode: 'readwrite' })
  } catch (error) {
    if ((error as DOMException).name === 'AbortError') return null
    throw error
  }
}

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

export async function writeAsset(dir: FileSystemDirectoryHandle, name: string, asset: AssetRef): Promise<void> {
  const handle = await dir.getFileHandle(name, { create: true })
  const writable = await handle.createWritable()
  try {
    await downloadAsset(asset, (bytes) => writable.write(bytes as Uint8Array<ArrayBuffer>))
  } catch (error) {
    await writable.abort().catch(() => undefined)
    throw error
  }
  await writable.close()
}
