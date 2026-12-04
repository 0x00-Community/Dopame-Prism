export const MAGIC = 0x31465044
export const HEADER = 12
export const MAX_JSON = 16 * 1024 * 1024
export const MAX_BIN = 256 * 1024 * 1024
export const MAX_HTTP_BODY = 64 * 1024 * 1024

export const FRAME_ROOM = 256

export interface Frame {
  readonly json: unknown
  readonly bin: Uint8Array
  readonly room: number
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

export class FrameDecoder {
  readonly #head = new Uint8Array(HEADER)
  #headHave = 0
  #body: Uint8Array | null = null
  #jsonLen = 0
  #have = 0

  push(chunk: Uint8Array): Frame[] {
    const frames: Frame[] = []
    let at = 0
    for (;;) {
      if (!this.#body) {
        const take = Math.min(HEADER - this.#headHave, chunk.byteLength - at)
        this.#head.set(chunk.subarray(at, at + take), this.#headHave)
        this.#headHave += take
        at += take
        if (this.#headHave < HEADER) break
        const view = new DataView(this.#head.buffer)
        if (view.getUint32(0, true) !== MAGIC) throw new Error('worker stream lost frame sync')
        const jsonLen = view.getUint32(4, true)
        const binLen = view.getUint32(8, true)
        if (jsonLen > MAX_JSON || binLen > MAX_BIN) throw new Error(`worker frame too large: json ${jsonLen}, bin ${binLen}`)
        this.#body = new Uint8Array(FRAME_ROOM + jsonLen + binLen)
        this.#jsonLen = jsonLen
        this.#have = 0
      }
      const body = this.#body
      const take = Math.min(body.byteLength - FRAME_ROOM - this.#have, chunk.byteLength - at)
      body.set(chunk.subarray(at, at + take), FRAME_ROOM + this.#have)
      this.#have += take
      at += take
      if (FRAME_ROOM + this.#have < body.byteLength) break
      const start = FRAME_ROOM + this.#jsonLen
      frames.push({ json: JSON.parse(utf8Decoder.decode(body.subarray(FRAME_ROOM, start))), bin: body.subarray(start), room: start })
      this.#body = null
      this.#headHave = 0
      if (at === chunk.byteLength) break
    }
    return frames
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

export function encodeHttpBody(json: unknown, bin?: Uint8Array, room = 0): Uint8Array<ArrayBuffer> {
  const text = utf8Encoder.encode(JSON.stringify(json))
  const prefix = 4 + text.byteLength
  const size = prefix + (bin?.byteLength ?? 0)
  const buffer = bin?.buffer
  const inPlace = bin !== undefined && prefix <= room && buffer instanceof ArrayBuffer
  const out = inPlace ? new Uint8Array(buffer, bin.byteOffset - prefix, size) : new Uint8Array(new ArrayBuffer(size))
  new DataView(out.buffer, out.byteOffset, 4).setUint32(0, text.byteLength, true)
  out.set(text, 4)
  if (!inPlace && bin && bin.byteLength > 0) out.set(bin, prefix)
  return out
}
