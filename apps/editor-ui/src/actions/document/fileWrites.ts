import { copyName, sameFileVerdict, sameName, strongest, type Precheck, type SameFile, type SaveChoice, type TargetFacts, type WriteKind } from '../../model/saveFlow.ts'
import type { CompatReport } from '../../model/types.ts'
import { fileIn, pickSaveHandle, writeBytes, type FileType } from '../../platform/fileAccess.ts'
import { bytesDigest } from '../../session/assets.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { runSave, type EncodedAsset } from './saveFlow.ts'

export function answerSavePrecheck(choice: SaveChoice): void {
  const prompt = store.state.savePrecheck
  store.set({ dialog: null, savePrecheck: null })
  prompt?.resolve(choice)
}

export function askSavePrecheck(file: string, label: string, kind: WriteKind, replaces: SameFile, precheck: Precheck): Promise<SaveChoice> {
  answerSavePrecheck('cancel')
  return new Promise((resolve) => {
    store.set({ dialog: 'savePrecheck', savePrecheck: { file, label, kind, replaces, precheck, resolve }, status: '' })
  })
}

async function exists(handle: FileSystemFileHandle): Promise<boolean | null> {
  try {
    await handle.getFile()
    return true
  } catch (error) {
    return (error as { name?: string } | null)?.name === 'NotFoundError' ? false : null
  }
}

export async function sameFile(a: FileSystemFileHandle | null, b: FileSystemFileHandle | null): Promise<SameFile> {
  if (!a || !b) return 'no'
  const sameHandle = a === b
  const sameEntry = sameHandle || (await a.isSameEntry(b).catch(() => false))
  const named = sameName(a.name, b.name)
  const targetExists = sameEntry || !named ? null : await exists(a)
  return sameFileVerdict({ sameHandle, sameEntry, sameName: named, targetExists })
}

export async function targetFacts(doc: DocumentSession, target: FileSystemFileHandle): Promise<TargetFacts> {
  const original = await sameFile(target, doc.saving.original)
  const saved = await sameFile(target, doc.saving.savedTo)
  return { original, own: strongest(original, saved), lastSave: saved === 'yes' }
}

export function logPrecheck(name: string, p: Precheck): void {
  console.info(`[save] precheck ${name}: ${p.unverified.length} from opening, ${p.degraded.length} changed, ${p.lost.length} not kept`)
}

export interface CopyRequest<A extends EncodedAsset> {
  readonly doc: DocumentSession
  readonly handle: FileSystemFileHandle
  readonly label: string
  readonly types: readonly FileType[]
  readonly encode: () => Promise<A>
  readonly write: (handle: FileSystemFileHandle, asset: A) => Promise<void>
  readonly release?: (asset: A) => void
}

export async function writeCopy<A extends EncodedAsset>(r: CopyRequest<A>): Promise<{ readonly handle: FileSystemFileHandle; readonly asset: A } | null> {
  const doc = r.doc
  const outcome = await runSave(
    { target: r.handle, kind: 'copy', history: doc.saving.history },
    {
      encode: r.encode,
      identify: (h) => targetFacts(doc, h),
      ask: (q) => {
        logPrecheck(q.target.name, q.precheck)
        return askSavePrecheck(q.target.name, r.label, q.kind, q.replaces, q.precheck)
      },
      pickCopy: (from) => pickSaveHandle(copyName(from.name), r.types, from),
      write: async (h, asset) => {
        console.info(`[save] write ${h.name} ${asset.sha256}`)
        await r.write(h, asset)
      },
      release: r.release ?? (() => undefined),
    },
  )
  if (outcome.kind === 'cancelled') {
    console.info(`[save] cancelled ${r.handle.name}`)
    store.set({ status: '' })
    return null
  }
  doc.saving = { ...doc.saving, history: outcome.history }
  return { handle: outcome.handle, asset: outcome.asset }
}

export interface BytesBody extends EncodedAsset {
  readonly bytes: string | Blob | Uint8Array
}

export async function bytesBody(bytes: string | Blob | Uint8Array): Promise<BytesBody> {
  const raw = typeof bytes === 'string' ? new TextEncoder().encode(bytes) : bytes instanceof Blob ? new Uint8Array(await bytes.arrayBuffer()) : bytes
  return { bytes, size: raw.length, sha256: await bytesDigest(raw) }
}

export function writeBytesCopy(
  doc: DocumentSession,
  handle: FileSystemFileHandle,
  label: string,
  types: readonly FileType[],
  make: () => Promise<string | Blob | Uint8Array>,
  report?: CompatReport | null,
): Promise<{ readonly handle: FileSystemFileHandle; readonly asset: BytesBody } | null> {
  const encode = async (): Promise<BytesBody> => ({ ...(await bytesBody(await make())), ...(report ? { export_report: report } : {}) })
  return writeCopy({ doc, handle, label, types, encode, write: (h, body) => writeBytes(h, body.bytes) })
}

function ownHandles(): FileSystemFileHandle[] {
  return store.state.docs.flatMap((d) => [d.saving.original, d.saving.savedTo]).filter((h): h is FileSystemFileHandle => h !== null)
}

export class FolderWrites {
  readonly kept: string[] = []

  async file(dir: FileSystemDirectoryHandle, name: string): Promise<FileSystemFileHandle | null> {
    const existing = await dir.getFileHandle(name).catch(() => null)
    if (existing) {
      const verdict = strongest(...(await Promise.all(ownHandles().map((h) => sameFile(existing, h)))))
      if (verdict !== 'no') {
        console.info(`[save] kept ${name}: ${verdict === 'yes' ? 'it is' : 'it may be'} the file of an open document`)
        this.kept.push(name)
        return null
      }
    }
    return fileIn(dir, name)
  }

  note(): string {
    const n = this.kept.length
    return n ? `; ${n} file${n === 1 ? '' : 's'} not replaced because ${n === 1 ? 'it is' : 'they are'} the file of an open document: ${this.kept.join(', ')}` : ''
  }
}
