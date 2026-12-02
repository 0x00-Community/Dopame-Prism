import { spawnSync } from 'node:child_process'
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, join } from 'node:path'
import { pixelDiff } from '../apps/editor-ui/src/model/pixelDiff.ts'
import { lutFromWire, proofPixels, type ProofLut } from '../apps/editor-ui/src/model/proofLut.ts'
import { encodePng } from './lib/png.ts'
import { ROOT, WorkerClient } from './lib/worker.ts'

const [png, out = join(tmpdir(), 'proof-check')] = process.argv.slice(2)
if (!png) {
  console.error('usage: bun tools/proof-check.ts <image.png> [out dir]')
  console.error('Builds proof LUTs in the worker, applies them with the page reference (model/proofLut.ts),')
  console.error('writes the proofed and gamut-warning images, and on macOS compares with a ColorSync round trip (sips).')
  process.exit(2)
}
mkdirSync(out, { recursive: true })

const worker = new WorkerClient(join(ROOT, 'native', 'build', 'editor-worker'), { tempPrefix: 'proof-check-', requestPrefix: 'c' })
const call = worker.call.bind(worker)

function writePng(path: string, rgba: Uint8ClampedArray, w: number, h: number): void {
  writeFileSync(path, encodePng(rgba, w, h, 4))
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
  const d = pixelDiff(a, b, { width: w, height: h, channels: 3, strideA: 4, strideB: 3, x0, x1, threshold: 3 })
  return `max ${d.max} mean ${(d.sum / d.samples).toFixed(2)} >3: ${((100 * d.over) / d.samples).toFixed(1)}%`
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
  worker.close()
}
