import { perf } from '../platform/perf.ts'
import { call, newId, RpcError } from '../platform/rpc.ts'
import { writeFile } from '../platform/fileAccess.ts'
import { concatBytes } from '../formats/bytes.ts'

export interface AssetRef {
  readonly asset_id: string
  readonly name: string
  readonly mime: string
  readonly size: number
  readonly sha256: string
}

// The file behind a content address (asset_sha256 + asset_size) in an edit: uploaded again before the edit is
// sent again after an image engine restart, since the request names the bytes, not a lease (docs/native.md §6.120).
export interface AssetSource {
  readonly sha256: string
  readonly size: number
  readonly file: Blob
}

export type Progress = (done: number, total: number) => void

const CHUNK = 8 * 1024 * 1024
const READ = 8 * 1024 * 1024
const IN_FLIGHT = 3
const ATTEMPTS = 3
const HEX = Array.from({ length: 256 }, (_, i) => i.toString(16).padStart(2, '0'))

let warnedNoDigest = false

function subtle(): SubtleCrypto | null {
  const s = (globalThis.crypto as Crypto | undefined)?.subtle
  if (s) return s
  if (!warnedNoDigest) {
    warnedNoDigest = true
    console.log('[assets] crypto.subtle is missing (platform gap G12): chunks travel without checksums; the worker still hashes the whole file')
  }
  return null
}

function hex(bytes: Uint8Array): string {
  let out = ''
  for (const b of bytes) out += HEX[b]!
  return out
}

async function sha256(bytes: Uint8Array): Promise<Uint8Array | null> {
  const s = subtle()
  return s ? new Uint8Array(await s.digest('SHA-256', bytes as Uint8Array<ArrayBuffer>)) : null
}

export async function bytesDigest(bytes: Uint8Array): Promise<string> {
  const digest = await sha256(bytes)
  return digest ? hex(digest) : ''
}

export async function uploadFile(file: Blob & { readonly name?: string }, onProgress?: Progress): Promise<AssetRef> {
  const t0 = performance.now()
  const begun = await call<{ asset_id: string; chunk_bytes: number; chunks: number }>(
    'asset.begin',
    { name: file.name ?? '', mime: file.type || 'application/octet-stream', size: file.size, chunk_bytes: CHUNK },
    { idempotencyKey: newId('asset') },
  )
  const { asset_id: id, chunk_bytes: chunkBytes, chunks } = begun.result
  const digests: Array<Uint8Array | null> = new Array<Uint8Array | null>(chunks).fill(null)
  let next = 0
  let done = 0
  let readMs = 0
  let hashMs = 0
  const lane = async (): Promise<void> => {
    for (let index = next++; index < chunks; index = next++) {
      const start = index * chunkBytes
      const end = Math.min(file.size, start + chunkBytes)
      for (let attempt = 1; ; attempt++) {
        const r0 = performance.now()
        const bytes = new Uint8Array(await file.slice(start, end).arrayBuffer())
        const r1 = performance.now()
        const digest = await sha256(bytes)
        readMs += r1 - r0
        hashMs += performance.now() - r1
        try {
          await call('asset.chunk', { asset_id: id, offset: start, ...(digest ? { sha256: hex(digest) } : {}) }, { bin: bytes })
          digests[index] = digest
          break
        } catch (error) {
          if (!(error instanceof RpcError && error.retryable && attempt < ATTEMPTS)) throw error
        }
      }
      done += end - start
      onProgress?.(done, file.size)
    }
  }
  try {
    await Promise.all(Array.from({ length: Math.min(IN_FLIGHT, chunks) }, lane))
    const payload: Record<string, unknown> = { asset_id: id }
    const s = subtle()
    if (s && chunks > 0 && digests.every((d) => d)) {
      const manifest = new Uint8Array(chunks * 32)
      digests.forEach((d, i) => manifest.set(d!, i * 32))
      payload.chunks_sha256 = hex(new Uint8Array(await s.digest('SHA-256', manifest)))
    }
    const committed = await call<AssetRef>('asset.commit', payload, { idempotencyKey: newId('commit') })
    perf.span('asset', 'upload', performance.now() - t0, { bytes: file.size, chunks, readMs: +readMs.toFixed(1), hashMs: +hashMs.toFixed(1) })
    return committed.result
  } catch (error) {
    void call('asset.abort', { asset_id: id }).catch(() => undefined)
    throw error
  }
}

export async function downloadAsset(ref: AssetRef, sink: (bytes: Uint8Array) => Promise<void>, onProgress?: Progress): Promise<void> {
  const t0 = performance.now()
  const read = (offset: number) => ({ offset, reply: call<{ length: number }>('asset.read', { asset_id: ref.asset_id, offset, length: READ }) })
  const queue: Array<ReturnType<typeof read>> = []
  let offset = 0
  let next = 0
  const fill = () => {
    while (queue.length < IN_FLIGHT && next < ref.size) {
      queue.push(read(next))
      next += READ
    }
  }
  fill()
  while (queue.length) {
    const head = queue.shift()!
    const reply = await head.reply
    const got = reply.bin.byteLength
    if (got === 0) throw new Error(`asset ${ref.asset_id} ended at ${offset} of ${ref.size} bytes`)
    offset += got
    if (got !== Math.min(READ, ref.size - head.offset)) {
      await Promise.allSettled(queue.map((q) => q.reply))
      queue.length = 0
      next = offset
    }
    fill()
    await sink(reply.bin)
    onProgress?.(offset, ref.size)
  }
  perf.span('asset', 'download', performance.now() - t0, { bytes: ref.size, inFlight: IN_FLIGHT })
}

export function releaseAsset(ref: AssetRef): void {
  void call('asset.release', { asset_id: ref.asset_id }).catch(() => undefined)
}

export async function readAsset(ref: AssetRef): Promise<Uint8Array> {
  const parts: Uint8Array[] = []
  await downloadAsset(ref, async (bytes) => {
    parts.push(bytes.slice())
  })
  return concatBytes(parts)
}

export function saveAsset(handle: FileSystemFileHandle, ref: AssetRef, onProgress?: Progress): Promise<void> {
  return writeFile(handle, (stream) => downloadAsset(ref, (bytes) => stream.write(bytes as Uint8Array<ArrayBuffer>), onProgress))
}
