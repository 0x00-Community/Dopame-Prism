import { Buffer } from 'node:buffer'

export const MAGIC = 0x31465044
export const HEADER = 12
export const MAX_JSON = 16 * 1024 * 1024
export const MAX_BIN = 256 * 1024 * 1024
export const MAX_HTTP_BODY = 64 * 1024 * 1024

export interface Frame {
  readonly json: unknown
  readonly bin: Buffer
}

export function encodeFrame(json: unknown, bin?: Uint8Array): Buffer[] {
  const text = Buffer.from(JSON.stringify(json), 'utf8')
  const head = Buffer.alloc(HEADER)
  head.writeUInt32LE(MAGIC, 0)
  head.writeUInt32LE(text.length, 4)
  head.writeUInt32LE(bin?.byteLength ?? 0, 8)
  return bin && bin.byteLength > 0 ? [head, text, Buffer.from(bin.buffer, bin.byteOffset, bin.byteLength)] : [head, text]
}

export class FrameDecoder {
  #chunks: Buffer[] = []
  #have = 0

  push(chunk: Buffer): Frame[] {
    this.#chunks.push(chunk)
    this.#have += chunk.length
    const frames: Frame[] = []
    for (;;) {
      if (this.#have < HEADER) break
      const head = this.#peek(HEADER)
      if (head.readUInt32LE(0) !== MAGIC) throw new Error('worker stream lost frame sync')
      const jsonLen = head.readUInt32LE(4)
      const binLen = head.readUInt32LE(8)
      if (jsonLen > MAX_JSON || binLen > MAX_BIN) throw new Error(`worker frame too large: json ${jsonLen}, bin ${binLen}`)
      const total = HEADER + jsonLen + binLen
      if (this.#have < total) break
      const all = this.#take(total)
      const json = JSON.parse(all.subarray(HEADER, HEADER + jsonLen).toString('utf8'))
      frames.push({ json, bin: all.subarray(HEADER + jsonLen) })
    }
    return frames
  }

  #peek(n: number): Buffer {
    if (this.#chunks[0]!.length >= n) return this.#chunks[0]!
    const joined = Buffer.concat(this.#chunks)
    this.#chunks = [joined]
    return joined
  }

  #take(n: number): Buffer {
    const joined = this.#chunks.length === 1 ? this.#chunks[0]! : Buffer.concat(this.#chunks)
    const out = joined.subarray(0, n)
    const rest = joined.subarray(n)
    this.#chunks = rest.length > 0 ? [rest] : []
    this.#have = rest.length
    return out
  }
}

export function decodeHttpBody(body: Uint8Array): { json: Record<string, unknown>; bin: Uint8Array } {
  if (body.byteLength < 4) throw new Error('frame body shorter than its length prefix')
  const view = new DataView(body.buffer, body.byteOffset, body.byteLength)
  const jsonLen = view.getUint32(0, true)
  if (jsonLen > MAX_JSON || 4 + jsonLen > body.byteLength) throw new Error('frame body json length out of range')
  const json = JSON.parse(new TextDecoder().decode(body.subarray(4, 4 + jsonLen))) as Record<string, unknown>
  return { json, bin: body.subarray(4 + jsonLen) }
}

export function encodeHttpBody(json: unknown, bin?: Uint8Array): Uint8Array<ArrayBuffer> {
  const text = Buffer.from(JSON.stringify(json), 'utf8')
  const out = new Uint8Array(new ArrayBuffer(4 + text.length + (bin?.byteLength ?? 0)))
  new DataView(out.buffer).setUint32(0, text.length, true)
  out.set(text, 4)
  if (bin && bin.byteLength > 0) out.set(bin, 4 + text.length)
  return out
}
