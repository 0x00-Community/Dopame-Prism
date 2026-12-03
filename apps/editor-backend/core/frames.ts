export const MAGIC = 0x31465044
export const HEADER = 12
export const MAX_JSON = 16 * 1024 * 1024
export const MAX_BIN = 256 * 1024 * 1024
export const MAX_HTTP_BODY = 64 * 1024 * 1024

export interface Frame {
  readonly json: unknown
  readonly bin: Uint8Array
}

const utf8Encoder = new TextEncoder()
const utf8Decoder = new TextDecoder()

export function encodeFrame(json: unknown, bin?: Uint8Array): Uint8Array[] {
  const text = utf8Encoder.encode(JSON.stringify(json))
  const head = new Uint8Array(HEADER)
  const view = new DataView(head.buffer)
  view.setUint32(0, MAGIC, true)
  view.setUint32(4, text.byteLength, true)
  view.setUint32(8, bin?.byteLength ?? 0, true)
  return bin && bin.byteLength > 0 ? [head, text, bin] : [head, text]
}

function concat(chunks: readonly Uint8Array[], total: number): Uint8Array {
  const out = new Uint8Array(total)
  let at = 0
  for (const chunk of chunks) {
    out.set(chunk, at)
    at += chunk.byteLength
  }
  return out
}

export class FrameDecoder {
  #chunks: Uint8Array[] = []
  #have = 0

  push(chunk: Uint8Array): Frame[] {
    this.#chunks.push(chunk)
    this.#have += chunk.byteLength
    const frames: Frame[] = []
    for (;;) {
      if (this.#have < HEADER) break
      const head = this.#peek(HEADER)
      const view = new DataView(head.buffer, head.byteOffset, HEADER)
      if (view.getUint32(0, true) !== MAGIC) throw new Error('worker stream lost frame sync')
      const jsonLen = view.getUint32(4, true)
      const binLen = view.getUint32(8, true)
      if (jsonLen > MAX_JSON || binLen > MAX_BIN) throw new Error(`worker frame too large: json ${jsonLen}, bin ${binLen}`)
      const total = HEADER + jsonLen + binLen
      if (this.#have < total) break
      const all = this.#take(total)
      const json = JSON.parse(utf8Decoder.decode(all.subarray(HEADER, HEADER + jsonLen)))
      frames.push({ json, bin: all.subarray(HEADER + jsonLen) })
    }
    return frames
  }

  #peek(n: number): Uint8Array {
    if (this.#chunks[0]!.byteLength >= n) return this.#chunks[0]!
    const joined = concat(this.#chunks, this.#have)
    this.#chunks = [joined]
    return joined
  }

  #take(n: number): Uint8Array {
    const joined = this.#chunks.length === 1 ? this.#chunks[0]! : concat(this.#chunks, this.#have)
    const out = joined.subarray(0, n)
    const rest = joined.subarray(n)
    this.#chunks = rest.byteLength > 0 ? [rest] : []
    this.#have = rest.byteLength
    return out
  }
}

export function decodeHttpBody(body: Uint8Array): { json: Record<string, unknown>; bin: Uint8Array } {
  if (body.byteLength < 4) throw new Error('frame body shorter than its length prefix')
  const view = new DataView(body.buffer, body.byteOffset, body.byteLength)
  const jsonLen = view.getUint32(0, true)
  if (jsonLen > MAX_JSON || 4 + jsonLen > body.byteLength) throw new Error('frame body json length out of range')
  const json = JSON.parse(utf8Decoder.decode(body.subarray(4, 4 + jsonLen))) as Record<string, unknown>
  return { json, bin: body.subarray(4 + jsonLen) }
}

export function encodeHttpBody(json: unknown, bin?: Uint8Array): Uint8Array<ArrayBuffer> {
  const text = utf8Encoder.encode(JSON.stringify(json))
  const out = new Uint8Array(new ArrayBuffer(4 + text.byteLength + (bin?.byteLength ?? 0)))
  new DataView(out.buffer).setUint32(0, text.byteLength, true)
  out.set(text, 4)
  if (bin && bin.byteLength > 0) out.set(bin, 4 + text.byteLength)
  return out
}
