import { spawn, spawnSync } from 'node:child_process'
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { deflateSync } from 'node:zlib'
import { lutFromWire, proofPixels, type ProofLut } from '../apps/editor-ui/src/model/proofLut.ts'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const MAGIC = 0x31465044
type Json = Record<string, unknown>

const [png, out = join(tmpdir(), 'proof-check')] = process.argv.slice(2)
if (!png) {
  console.error('usage: bun tools/proof-check.ts <image.png> [out dir]')
  console.error('Builds proof LUTs in the worker, applies them with the page reference (model/proofLut.ts),')
  console.error('writes the proofed and gamut-warning images, and on macOS compares with a ColorSync round trip (sips).')
  process.exit(2)
}
mkdirSync(out, { recursive: true })

const dataDir = mkdtempSync(join(tmpdir(), 'proof-check-'))
const proc = spawn(join(ROOT, 'native', 'build', 'editor-worker'), ['--data-dir', dataDir])
let buf = new Uint8Array(0)
let waiters: Array<() => void> = []
proc.stdout.on('data', (chunk: Uint8Array) => {
  const next = new Uint8Array(buf.length + chunk.length)
  next.set(buf)
  next.set(chunk, buf.length)
  buf = next
  for (const w of waiters.splice(0)) w()
})

async function read(n: number): Promise<Uint8Array> {
  while (buf.length < n) await new Promise<void>((resolve) => waiters.push(resolve))
  const got = buf.slice(0, n)
  buf = buf.slice(n)
  return got
}

let seq = 0
async function call(method: string, payload: Json, binary = new Uint8Array(0)): Promise<{ result: Json; bin: Uint8Array }> {
  const body = new TextEncoder().encode(JSON.stringify({ protocol_version: '1.0', request_id: `c${++seq}`, method, payload }))
  const head = new Uint8Array(12)
  const view = new DataView(head.buffer)
  view.setUint32(0, MAGIC, true)
  view.setUint32(4, body.length, true)
  view.setUint32(8, binary.length, true)
  proc.stdin.write(head)
  proc.stdin.write(body)
  if (binary.length > 0) proc.stdin.write(binary)
  const h = new DataView((await read(12)).buffer)
  const reply = JSON.parse(new TextDecoder().decode(await read(h.getUint32(4, true)))) as { ok: boolean; result: Json; error?: unknown }
  const bin = h.getUint32(8, true) > 0 ? await read(h.getUint32(8, true)) : new Uint8Array(0)
  if (!reply.ok) throw new Error(`${method} failed: ${JSON.stringify(reply.error)}`)
  return { result: reply.result, bin }
}

const crcTable = Array.from({ length: 256 }, (_, n) => {
  let c = n
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1
  return c >>> 0
})
function crc(b: Uint8Array): number {
  let c = 0xffffffff
  for (const v of b) c = crcTable[(c ^ v) & 255]! ^ (c >>> 8)
  return (c ^ 0xffffffff) >>> 0
}
function chunk(type: string, data: Uint8Array): Buffer {
  const b = Buffer.alloc(12 + data.length)
  b.writeUInt32BE(data.length, 0)
  b.write(type, 4, 'ascii')
  Buffer.from(data).copy(b, 8)
  b.writeUInt32BE(crc(b.subarray(4, 8 + data.length)), 8 + data.length)
  return b
}
function writePng(path: string, rgba: Uint8ClampedArray, w: number, h: number): void {
  const raw = new Uint8Array(h * (w * 4 + 1))
  for (let y = 0; y < h; y++) raw.set(rgba.subarray(y * w * 4, (y + 1) * w * 4), y * (w * 4 + 1) + 1)
  const ihdr = Buffer.alloc(13)
  ihdr.writeUInt32BE(w, 0)
  ihdr.writeUInt32BE(h, 4)
  ihdr[8] = 8
  ihdr[9] = 6
  writeFileSync(path, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(raw)), chunk('IEND', new Uint8Array())]))
}

function readBmp(path: string): { w: number; h: number; rgb: Uint8Array } {
  const b = readFileSync(path)
  const off = b.readUInt32LE(10)
  const w = b.readInt32LE(18)
  const hr = b.readInt32LE(22)
  const h = Math.abs(hr)
  const bpp = b.readUInt16LE(28) / 8
  const stride = Math.ceil((w * bpp) / 4) * 4
  const rgb = new Uint8Array(w * h * 3)
  for (let y = 0; y < h; y++) {
    const sy = hr < 0 ? y : h - 1 - y
    for (let x = 0; x < w; x++) {
      const o = off + sy * stride + x * bpp
      rgb.set([b[o + 2]!, b[o + 1]!, b[o]!], (y * w + x) * 3)
    }
  }
  return { w, h, rgb }
}

function stats(a: Uint8ClampedArray, b: Uint8Array, w: number, x0: number, x1: number, h: number): string {
  let max = 0
  let sum = 0
  let over3 = 0
  let n = 0
  for (let y = 0; y < h; y++) {
    for (let x = x0; x < x1; x++) {
      for (let c = 0; c < 3; c++) {
        const d = Math.abs(a[(y * w + x) * 4 + c]! - b[(y * w + x) * 3 + c]!)
        max = Math.max(max, d)
        sum += d
        over3 += d > 3 ? 1 : 0
        n++
      }
    }
  }
  return `max ${max} mean ${(sum / n).toFixed(2)} >3: ${((100 * over3) / n).toFixed(1)}%`
}

try {
  const opened = await call('document.open_png', { name: basename(png) }, readFileSync(png))
  const snap = opened.result as { document_id: string; width: number; height: number }
  const { width: w, height: h, document_id: id } = snap
  const listed = (await call('proof.profiles', {})).result as { profiles: Array<{ name: string; path: string }>; working: string }
  console.log(`profiles: ${listed.profiles.map((p) => p.name).join(', ')}; working ${listed.working}`)
  const raw = (await call('composite.read', { document_id: id, rect: { x: 0, y: 0, w, h }, level: 0 })).bin
  const results: string[] = []
  for (const profile of listed.profiles) {
    const slug = profile.name.replace(/[^A-Za-z0-9]+/g, '-').toLowerCase()
    let lut: ProofLut | null = null
    for (const size of [17, 33, 65]) {
      const t0 = performance.now()
      const r = await call('proof.lut', { document_id: id, profile: profile.path, intent: 'relative', bpc: true, size })
      const ms = performance.now() - t0
      const built = lutFromWire(r.bin, size, r.result.out_of_gamut as number)
      results.push(`${profile.name} ${size}^3: worker build ${(r.result.build_ms as number).toFixed(1)} ms, round trip ${ms.toFixed(1)} ms, ${r.bin.length} bytes on the wire, ${built.nodes.byteLength} bytes as f32, out-of-gamut nodes ${built.outOfGamut}`)
      if (size === 33) lut = built
    }
    if (!lut) continue
    const proofed = new Uint8ClampedArray(raw)
    const t1 = performance.now()
    proofPixels(proofed, lut, false)
    results.push(`${profile.name}: page reference applies the LUT to ${w}x${h} in ${(performance.now() - t1).toFixed(1)} ms`)
    writePng(join(out, `${slug}-proof.png`), proofed, w, h)
    const warned = new Uint8ClampedArray(raw)
    proofPixels(warned, lut, true, new Uint8ClampedArray(raw))
    writePng(join(out, `${slug}-gamut.png`), warned, w, h)
    let grey = 0
    for (let i = 0; i < warned.length; i += 4) grey += warned[i] === 128 && warned[i + 1] === 128 && warned[i + 2] === 128 && (raw[i] !== 128 || raw[i + 1] !== 128) ? 1 : 0
    results.push(`${profile.name}: gamut warning marks ${((100 * grey) / (w * h)).toFixed(1)}% of the pixels`)
    if (process.platform === 'darwin' && !profile.path.startsWith('builtin:')) {
      const cmyk = join(out, `${slug}-colorsync-cmyk.tiff`)
      const back = join(out, `${slug}-colorsync.bmp`)
      const a = spawnSync('sips', ['-m', profile.path, png, '--out', cmyk], { encoding: 'utf8' })
      const b = spawnSync('sips', ['-m', '/System/Library/ColorSync/Profiles/sRGB Profile.icc', '-s', 'format', 'bmp', cmyk, '--out', back], { encoding: 'utf8' })
      if (a.status === 0 && b.status === 0) {
        const ref = readBmp(back)
        if (ref.w === w && ref.h === h) {
          results.push(`${profile.name} vs ColorSync (sips, its default intent) whole: ${stats(proofed, ref.rgb, w, 0, w, h)}`)
          results.push(`${profile.name} vs ColorSync left half: ${stats(proofed, ref.rgb, w, 0, w >> 1, h)}; right half: ${stats(proofed, ref.rgb, w, w >> 1, w, h)}`)
          const unproofed = new Uint8ClampedArray(raw)
          results.push(`unproofed vs ColorSync round trip (for scale): ${stats(unproofed, ref.rgb, w, 0, w, h)}`)
        }
      } else {
        results.push(`${profile.name}: sips failed: ${a.stderr}${b.stderr}`)
      }
    }
  }
  for (const line of results) console.log(line)
} finally {
  proc.stdin.end()
  rmSync(dataDir, { recursive: true, force: true })
}
