import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { decodeHttpBody, encodeFrame, encodeHttpBody, FRAME_ROOM, FrameDecoder, HEADER, MAGIC, MAX_BIN } from './frames.ts'

function concat(parts: readonly Uint8Array[]): Uint8Array {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.byteLength, 0))
  let at = 0
  for (const part of parts) {
    out.set(part, at)
    at += part.byteLength
  }
  return out
}

function pattern(length: number): Uint8Array {
  const out = new Uint8Array(length)
  for (let i = 0; i < length; i++) out[i] = (i * 31 + (i >>> 8)) & 0xff
  return out
}

function header(jsonLen: number, binLen: number, magic = MAGIC): Uint8Array {
  const head = new Uint8Array(HEADER)
  const view = new DataView(head.buffer)
  view.setUint32(0, magic, true)
  view.setUint32(4, jsonLen, true)
  view.setUint32(8, binLen, true)
  return head
}

describe('DPF1 frames on Uint8Array', () => {
  test('round trip with and without a binary block, non-ASCII JSON included', () => {
    const json = { request_id: 'b1', name: 'Café 图层 ✓', n: [1, 2.5, null] }
    const bin = pattern(1000)
    const parts = encodeFrame(json, bin)
    assert.equal(parts.length, 3)
    assert.equal(parts[2], bin)
    const wire = concat(parts)
    assert.deepEqual([...wire.subarray(0, 4)], [0x44, 0x50, 0x46, 0x31])
    const frames = new FrameDecoder().push(wire)
    assert.equal(frames.length, 1)
    assert.deepEqual(frames[0]!.json, json)
    assert.deepEqual(frames[0]!.bin, bin)
    assert.equal(Object.getPrototypeOf(frames[0]!.bin), Uint8Array.prototype)
    assert.equal(encodeFrame(json, new Uint8Array(0)).length, 2)
    const bare = new FrameDecoder().push(concat(encodeFrame({ ok: true })))
    assert.deepEqual(bare[0]!.json, { ok: true })
    assert.equal(bare[0]!.bin.byteLength, 0)
  })

  test('partial frames: byte by byte, split inside the header, two frames and a tail in one chunk', () => {
    const first = concat(encodeFrame({ id: 1 }, pattern(300)))
    const second = concat(encodeFrame({ id: 2 }))
    const third = concat(encodeFrame({ id: 3 }, pattern(5)))
    const decoder = new FrameDecoder()
    for (let i = 0; i < first.byteLength - 1; i++) assert.deepEqual(decoder.push(first.subarray(i, i + 1)), [])
    const one = decoder.push(first.subarray(first.byteLength - 1))
    assert.deepEqual(one.map((f) => f.json), [{ id: 1 }])
    assert.deepEqual(one[0]!.bin, pattern(300))
    const stream = concat([second, third, first.subarray(0, 7)])
    const two = decoder.push(stream.subarray(0, 5))
    assert.deepEqual(two, [])
    const rest = decoder.push(stream.subarray(5))
    assert.deepEqual(rest.map((f) => f.json), [{ id: 2 }, { id: 3 }])
    assert.deepEqual(rest[1]!.bin, pattern(5))
    const last = decoder.push(first.subarray(7))
    assert.deepEqual(last.map((f) => f.json), [{ id: 1 }])
    assert.deepEqual(last[0]!.bin, pattern(300))
  })

  test('decodes chunks that are views into a larger buffer', () => {
    const wire = concat(encodeFrame({ id: 'view' }, pattern(64)))
    const backing = new Uint8Array(wire.byteLength + 20)
    backing.set(wire, 10)
    const frames = new FrameDecoder().push(backing.subarray(10, 10 + wire.byteLength))
    assert.deepEqual(frames[0]!.json, { id: 'view' })
    assert.deepEqual(frames[0]!.bin, pattern(64))
  })

  test('a 64 MiB frame arriving in 64 KiB chunks', () => {
    const size = 64 * 1024 * 1024
    const bin = pattern(size)
    const wire = concat(encodeFrame({ id: 'big', rect: { w: 4096, h: 4096 } }, bin))
    const decoder = new FrameDecoder()
    let frames: ReturnType<FrameDecoder['push']> = []
    for (let at = 0; at < wire.byteLength; at += 65536) {
      assert.equal(frames.length, 0)
      frames = decoder.push(wire.subarray(at, at + 65536))
    }
    assert.equal(frames.length, 1)
    assert.equal(frames[0]!.bin.byteLength, size)
    for (const at of [0, 1, 65535, 65536, size / 2 + 3, size - 1]) assert.equal(frames[0]!.bin[at], bin[at])
  })

  test('refuses lost sync and frames above the limits before buffering them', () => {
    assert.throws(() => new FrameDecoder().push(header(2, 0, 0x12345678)), /lost frame sync/)
    assert.throws(() => new FrameDecoder().push(header(2, MAX_BIN + 1)), /worker frame too large: json 2, bin 268435457/)
  })
})

describe('HTTP frame body', () => {
  test('round trip, also from a view with an offset', () => {
    const body = encodeHttpBody({ request_id: 'p1', label: 'é' }, pattern(10))
    const { json, bin } = decodeHttpBody(body)
    assert.deepEqual(json, { request_id: 'p1', label: 'é' })
    assert.deepEqual(bin, pattern(10))
    const backing = new Uint8Array(body.byteLength + 3)
    backing.set(body, 3)
    assert.deepEqual(decodeHttpBody(backing.subarray(3)).json, { request_id: 'p1', label: 'é' })
    assert.equal(decodeHttpBody(encodeHttpBody({ a: 1 })).bin.byteLength, 0)
  })

  test('a decoded frame becomes the HTTP body in place when the new JSON fits in its room', () => {
    const bin = pattern(4096)
    const wire = concat(encodeFrame({ request_id: 'b7', ok: true }, bin))
    const decoder = new FrameDecoder()
    const frame = [...decoder.push(wire.subarray(0, 100)), ...decoder.push(wire.subarray(100))][0]!
    assert.equal(frame.room, FRAME_ROOM + wire.byteLength - HEADER - bin.byteLength)
    const reply = { request_id: 'page-request-0123456789', ok: true }
    const body = encodeHttpBody(reply, frame.bin, frame.room)
    assert.equal(body.buffer, frame.bin.buffer)
    assert.equal(body.byteOffset + body.byteLength, frame.bin.byteOffset + frame.bin.byteLength)
    const back = decodeHttpBody(body)
    assert.deepEqual(back.json, reply)
    assert.deepEqual(back.bin, bin)
    const long = { request_id: 'x'.repeat(frame.room), ok: true }
    const copied = encodeHttpBody(long, frame.bin, frame.room)
    assert.notEqual(copied.buffer, frame.bin.buffer)
    assert.deepEqual(decodeHttpBody(copied).json, long)
    assert.deepEqual(decodeHttpBody(copied).bin, bin)
    const plain = encodeHttpBody(reply, frame.bin)
    assert.notEqual(plain.buffer, frame.bin.buffer)
    assert.deepEqual(decodeHttpBody(plain).bin, bin)
  })

  test('rejects a short body and a JSON length past the end', () => {
    assert.throws(() => decodeHttpBody(new Uint8Array(3)), /shorter than its length prefix/)
    const body = encodeHttpBody({ a: 1 })
    new DataView(body.buffer).setUint32(0, body.byteLength, true)
    assert.throws(() => decodeHttpBody(body), /json length out of range/)
  })
})
