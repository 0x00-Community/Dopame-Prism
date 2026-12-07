import { createHash } from 'node:crypto'
import { exportBits } from '../../apps/editor-ui/src/model/exportOutcome.ts'
import type { ExportFormat } from '../../apps/editor-ui/src/model/types.ts'
import { type FileFacts, probeFile } from './fileProbe.ts'
import type { WorkerClient } from './worker.ts'

type Json = Record<string, unknown>

export const BEGIN = '<!-- export-matrix:begin -->'
export const END = '<!-- export-matrix:end -->'

const W = 64
const H = 48
const DETAIL_W = 96
const DETAIL_H = 64
const RAMP_W = 4096
const CHUNK = 8 << 20
const NARROWED = '16 bits per channel saved as 8'

export interface Operation {
  readonly id: string
  readonly label: string
  readonly scale: boolean
  readonly matte: boolean
  readonly convert: boolean
}

export const OPERATIONS: readonly Operation[] = [
  { id: 'none', label: '原尺寸', scale: false, matte: false, convert: false },
  { id: 'resize', label: '缩放 50 %', scale: true, matte: false, convert: false },
  { id: 'matte', label: '铺白底', scale: false, matte: true, convert: false },
  { id: 'convert', label: 'P3 转 sRGB', scale: false, matte: false, convert: true },
  { id: 'all', label: '三项同时', scale: true, matte: true, convert: true },
]

const MODES = ['RGB', 'Gray'] as const
type Mode = (typeof MODES)[number]

const FORMATS: Readonly<Record<Mode, readonly string[]>> = {
  RGB: ['png', 'tiff', 'ppm', 'pam', 'raw', 'psd', 'jpeg', 'gif', 'bmp', 'tga'],
  Gray: ['png', 'tiff', 'pgm', 'pam', 'raw', 'psd', 'jpeg', 'gif', 'bmp', 'tga'],
}

const LAYERED = new Set(['psd', 'psb'])
const HOLDS_ICC = new Set(['png', 'tiff', 'jpeg', 'psd', 'psb'])
const FLATTENS = new Set(['pbm', 'pgm', 'ppm', 'raw'])
const DETAIL_FORMATS = ['png', 'tiff', 'ppm', 'pgm', 'pam', 'raw'] as const
const TOLERANCE = 0.51

export interface Cell {
  readonly mode: Mode
  readonly depth: number
  readonly format: string
  readonly op: Operation
  readonly requested: number
  readonly receipt: number | null
  readonly file: FileFacts
  readonly declared: boolean
  readonly wantProfile: string | null
  readonly receiptProfile: string | null
  readonly lowBytes: number | null
  readonly problems: readonly string[]
}

export interface Detail {
  readonly format: string
  readonly op: Operation
  readonly file: FileFacts
  readonly requested: string
  readonly receiptChannels: string
  readonly receiptSize: readonly [number, number]
  readonly iccMatches: boolean
  readonly maxError: number
  readonly samples: number
  readonly lowBytes: number
  readonly levels: number
  readonly referenceLevels: number
}

export interface MatrixResult {
  readonly cells: readonly Cell[]
  readonly details: readonly Detail[]
}

function random(seed: number): () => number {
  let s = seed >>> 0
  return () => {
    s = (Math.imul(s, 1664525) + 1013904223) >>> 0
    return s >>> 8
  }
}

function noise(w: number, h: number, seed: number): Uint16Array {
  const next = random(seed)
  const out = new Uint16Array(w * h * 4)
  for (let i = 0; i < out.length; i++) {
    let v = next() & 0xffff
    if (i % 4 === 3) v = 0x4000 + (v % 0xbf00)
    if (v >> 8 === (v & 255)) v ^= 1
    out[i] = v
  }
  return out
}

function ramp(w: number, h: number): Uint16Array {
  const out = new Uint16Array(w * h * 4)
  for (let i = 0; i < w * h; i++) {
    const v = 0x2000 + (i % w)
    out.set([v, v, v, 0xc0a5], i * 4)
  }
  return out
}

export function pam16(w: number, h: number, s: Uint16Array): Uint8Array {
  const head = new TextEncoder().encode(`P7\nWIDTH ${w}\nHEIGHT ${h}\nDEPTH 4\nMAXVAL 65535\nTUPLTYPE RGB_ALPHA\nENDHDR\n`)
  const out = new Uint8Array(head.length + s.length * 2)
  out.set(head)
  for (let i = 0; i < s.length; i++) {
    out[head.length + i * 2] = s[i]! >> 8
    out[head.length + i * 2 + 1] = s[i]! & 255
  }
  return out
}

export class WorkerSession {
  constructor(readonly worker: WorkerClient) {}

  async call(method: string, payload: Json, bin?: Uint8Array): Promise<{ result: Json; bin: Uint8Array }> {
    return this.worker.call(method, payload, bin)
  }

  async open(bytes: Uint8Array): Promise<{ id: string; rev: number }> {
    const asset = (await this.call('asset.begin', { name: 'in.pam', size: bytes.length, chunk_bytes: CHUNK })).result.asset_id as string
    for (let at = 0; at < bytes.length; at += CHUNK) {
      const part = bytes.subarray(at, at + CHUNK)
      await this.call('asset.chunk', { asset_id: asset, offset: at, sha256: createHash('sha256').update(part).digest('hex') }, part)
    }
    await this.call('asset.commit', { asset_id: asset })
    const doc = (await this.call('document.open', { asset_id: asset })).result
    await this.call('asset.release', { asset_id: asset })
    return { id: doc.document_id as string, rev: doc.revision as number }
  }

  async commit(doc: { id: string; rev: number }, operations: Json[]): Promise<void> {
    const tx = {
      schema_version: '1.0',
      transaction_id: `tx-${doc.id}-${doc.rev}`,
      document_id: doc.id,
      expected_revision: doc.rev,
      origin: 'human',
      label: 'export matrix',
      policy: { principal: 'user', scopes: ['document:write'], approved: true },
      operations,
    }
    doc.rev = (await this.call('edit.commit', { document_id: doc.id, transaction: tx })).result.revision as number
  }

  async export(doc: string, payload: Json): Promise<{ result: Json; bytes: Uint8Array }> {
    const result = (await this.call('document.export', { document_id: doc, ...payload })).result
    const size = result.size as number
    const parts: Uint8Array[] = []
    for (let at = 0; at < size; at += 1 << 20) parts.push((await this.call('asset.read', { asset_id: result.asset_id, offset: at, length: 1 << 20 })).bin)
    await this.call('asset.release', { asset_id: result.asset_id })
    return { result, bytes: new Uint8Array(Buffer.concat(parts)) }
  }
}

function exportPayload(format: string, op: Operation, w: number): Json {
  return {
    format,
    quality: 90,
    convert_srgb: op.convert,
    embed_profile: true,
    ...(op.scale ? { width: Math.round(w / 2), height: Math.round(H / 2) } : {}),
    ...(op.matte ? { matte: [255, 255, 255] } : {}),
  }
}

function lowShare(f: FileFacts): number | null {
  if (!f.samples || f.bits !== 16) return null
  const lanes = { Gray: 1, GrayA: 2, RGB: 3, RGBA: 4 }[f.channels] ?? 1
  const alpha = f.channels.endsWith('A') ? lanes - 1 : -1
  let low = 0
  let n = 0
  for (let i = 0; i < f.samples.length; i++) {
    if (i % lanes === alpha) continue
    low += f.samples[i]! % 257 !== 0 ? 1 : 0
    n++
  }
  return n ? low / n : null
}

function degradedLines(result: Json): string[] {
  const report = result.export_report as { degraded?: string[] } | undefined
  return report?.degraded ?? []
}

const shortProfile = (name: string | null) => (name === null ? '无' : name.startsWith('sRGB') ? 'sRGB' : name === 'Display P3' ? 'P3' : name)

interface Profiles {
  readonly p3: Uint8Array
  readonly srgb: Uint8Array
}

const sameBytes = (a: Uint8Array | undefined, b: Uint8Array) => !!a && a.length === b.length && a.every((v, i) => v === b[i])

function rawLayout(format: string, result: Json, lanes: number, bits: number) {
  return format === 'raw' ? { width: result.width as number, height: result.height as number, channels: lanes, bits } : undefined
}

async function cellsFor(s: WorkerSession, mode: Mode, depth: number, profiles: Profiles): Promise<Cell[]> {
  const doc = await s.open(pam16(W, H, noise(W, H, 83)))
  await s.commit(doc, [{ op: 'image.assign_profile', args: { profile: 'display-p3' } }])
  if (mode === 'Gray') await s.commit(doc, [{ op: 'image.mode', args: { color: 'gray' } }])
  if (depth === 8) await s.commit(doc, [{ op: 'image.mode', args: { depth: 8 } }])
  const snap = (await s.call('document.snapshot', { document_id: doc.id })).result
  const profile = (snap.color as { profile?: { name: string; tagged: boolean } } | undefined)?.profile
  const docProfile = profile?.tagged ? profile.name : null
  const out: Cell[] = []
  for (const format of FORMATS[mode]) {
    for (const op of OPERATIONS) {
      if (LAYERED.has(format) && op.id !== 'none') continue
      const { result, bytes } = await s.export(doc.id, exportPayload(format, op, W))
      const written = result.written as Json | undefined
      const receipt = written ? (written.bits_per_channel as number) : null
      const receiptProfile = written ? ((written.profile as string | null) ?? null) : ((result.profile as string | null) ?? null)
      const lanes = mode === 'Gray' ? 1 : 3
      const pixels = (result.width as number) * (result.height as number)
      const rawBits = receipt ?? (bytes.length / (pixels * lanes) === 2 ? 16 : 8)
      const file = probeFile(format, bytes, rawLayout(format, result, lanes, rawBits))
      const declared = degradedLines(result).some((l) => l.startsWith(NARROWED))
      const wantProfile = !HOLDS_ICC.has(format) ? null : op.convert && !LAYERED.has(format) ? 'sRGB IEC61966-2.1' : docProfile
      const problems: string[] = []
      const fileProfile = file.icc?.name ?? null
      if (receipt !== null && receipt !== file.bits) problems.push(`receipt says ${receipt} bits, file has ${file.bits}`)
      if (file.bits < depth && file.bits < 16 && !declared) problems.push(`${depth}-bit document written at ${file.bits} bits without a declared loss`)
      if (file.bits >= depth && declared) problems.push('declares a narrowing the file does not have')
      const pageBits = exportBits(format as ExportFormat, depth)
      if (pageBits !== file.bits) problems.push(`the page says ${pageBits} bits, the file has ${file.bits}`)
      if (fileProfile !== wantProfile) problems.push(`profile ${fileProfile ?? 'none'}, requested ${wantProfile ?? 'none'}`)
      if (receiptProfile !== fileProfile) problems.push(`receipt profile ${receiptProfile ?? 'none'}, file ${fileProfile ?? 'none'}`)
      const wantBytes = wantProfile === null ? null : wantProfile === 'Display P3' ? profiles.p3 : profiles.srgb
      if (wantBytes && file.icc && !sameBytes(file.icc.bytes, wantBytes)) problems.push(`embedded ${fileProfile ?? '?'} is not the ${wantProfile} profile byte for byte`)
      const receiptChannels = written ? (written.channels as string) : null
      if (receiptChannels !== null && receiptChannels !== file.channels) problems.push(`receipt says ${receiptChannels}, file has ${file.channels}`)
      const low = lowShare(file)
      if (low !== null && low < 0.5) problems.push(`16-bit file, but only ${(low * 100).toFixed(1)} % of samples use the low byte`)
      if (file.width !== result.width || file.height !== result.height) {
        problems.push(`file is ${file.width} × ${file.height}, receipt ${String(result.width)} × ${String(result.height)}`)
      }
      out.push({ mode, depth, format, op, requested: depth, receipt, file, declared, wantProfile, receiptProfile, lowBytes: low, problems })
    }
  }
  await s.call('document.close', { document_id: doc.id })
  return out
}

interface Shaper {
  readonly toXyz: number[]
  readonly trc: ((v: number) => number)[]
}

function s15(b: Uint8Array, at: number): number {
  return (((b[at]! << 24) | (b[at + 1]! << 16) | (b[at + 2]! << 8) | b[at + 3]!) | 0) / 65536
}

function shaper(icc: Uint8Array): Shaper {
  const tags = new Map<string, number>()
  const count = (icc[128]! << 24) | (icc[129]! << 16) | (icc[130]! << 8) | icc[131]!
  for (let i = 0; i < count; i++) {
    const at = 132 + i * 12
    tags.set(String.fromCharCode(...icc.subarray(at, at + 4)), (icc[at + 4]! << 24) | (icc[at + 5]! << 16) | (icc[at + 6]! << 8) | icc[at + 7]!)
  }
  const xyz = (tag: string) => [0, 1, 2].map((k) => s15(icc, tags.get(tag)! + 8 + k * 4))
  const curve = (tag: string): ((v: number) => number) => {
    const off = tags.get(tag)!
    const type = String.fromCharCode(...icc.subarray(off, off + 4))
    if (type === 'para') {
      const fn = (icc[off + 8]! << 8) | icc[off + 9]!
      const p = [0, 1, 2, 3, 4, 5, 6].map((k) => s15(icc, off + 12 + k * 4))
      const [g, a, b, c, d, e, f] = p as [number, number, number, number, number, number, number]
      const pw = (x: number) => (x > 0 ? Math.pow(x, g) : 0)
      if (fn === 0) return (x) => pw(x)
      if (fn === 1) return (x) => (x >= -b / a ? pw(a * x + b) : 0)
      if (fn === 2) return (x) => (x >= -b / a ? pw(a * x + b) + c : c)
      if (fn === 3) return (x) => (x >= d ? pw(a * x + b) : c * x)
      return (x) => (x >= d ? pw(a * x + b) + e : c * x + f)
    }
    const n = (icc[off + 8]! << 24) | (icc[off + 9]! << 16) | (icc[off + 10]! << 8) | icc[off + 11]!
    if (n === 0) return (x) => x
    if (n === 1) return (x) => Math.pow(x, ((icc[off + 12]! << 8) | icc[off + 13]!) / 256)
    const t = Array.from({ length: n }, (_, k) => ((icc[off + 12 + k * 2]! << 8) | icc[off + 13 + k * 2]!) / 65535)
    return (x) => {
      const pos = x * (n - 1)
      const i = Math.min(Math.floor(pos), n - 2)
      return t[i]! + (t[i + 1]! - t[i]!) * (pos - i)
    }
  }
  const [r, g, b] = [xyz('rXYZ'), xyz('gXYZ'), xyz('bXYZ')] as [number[], number[], number[]]
  return { toXyz: [r[0]!, g[0]!, b[0]!, r[1]!, g[1]!, b[1]!, r[2]!, g[2]!, b[2]!], trc: [curve('rTRC'), curve('gTRC'), curve('bTRC')] }
}

function invert3(m: number[]): number[] {
  const [a, b, c, d, e, f, g, h, i] = m as [number, number, number, number, number, number, number, number, number]
  const det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
  const adj = [e * i - f * h, c * h - b * i, b * f - c * e, f * g - d * i, a * i - c * g, c * d - a * f, d * h - e * g, b * g - a * h, a * e - b * d]
  return adj.map((v) => v / det)
}

function mul3(a: number[], b: number[]): number[] {
  const out: number[] = []
  for (let r = 0; r < 3; r++) for (let c = 0; c < 3; c++) out.push(a[r * 3]! * b[c]! + a[r * 3 + 1]! * b[3 + c]! + a[r * 3 + 2]! * b[6 + c]!)
  return out
}

function inverseCurve(f: (v: number) => number, y: number): number {
  if (y <= f(0)) return 0
  if (y >= f(1)) return 1
  let lo = 0
  let hi = 1
  for (let k = 0; k < 48; k++) {
    const mid = (lo + hi) / 2
    if (f(mid) < y) lo = mid
    else hi = mid
  }
  return (lo + hi) / 2
}

function bicubic(t: number): number {
  t = Math.abs(t)
  const a = -0.5
  if (t < 1) return ((a + 2) * t - (a + 3)) * t * t + 1
  if (t < 2) return ((a * t - 5 * a) * t + 8 * a) * t - 4 * a
  return 0
}

function taps(src: number, dst: number): [number, number][][] {
  const scale = src / dst
  const widen = scale > 2 ? scale : 1
  return Array.from({ length: dst }, (_, x) => {
    const u = (x + 0.5) * scale - 0.5
    const w = new Map<number, number>()
    let sum = 0
    for (let i = Math.ceil(u - 2 * widen); i <= Math.floor(u + 2 * widen); i++) {
      const k = bicubic((i - u) / widen)
      const at = Math.min(Math.max(i, 0), src - 1)
      w.set(at, (w.get(at) ?? 0) + k)
      sum += k
    }
    return [...w].filter(([, v]) => v !== 0).map(([i, v]) => [i, v / sum] as [number, number])
  })
}

function reference(
  source: Uint16Array,
  w: number,
  h: number,
  op: Operation,
  outW: number,
  outH: number,
  src: Shaper,
  dst: Shaper,
  format: string,
): Float64Array {
  let px = Float64Array.from(source, (v) => v / 65535)
  if (op.scale) {
    const tx = taps(w, outW)
    const ty = taps(h, outH)
    const out = new Float64Array(outW * outH * 4)
    for (let y = 0; y < outH; y++) {
      for (let x = 0; x < outW; x++) {
        const acc = [0, 0, 0, 0]
        for (const [sy, wy] of ty[y]!) {
          for (const [sx, wx] of tx[x]!) {
            const p = (sy * w + sx) * 4
            const k = wy * wx
            for (let c = 0; c < 3; c++) acc[c]! += k * px[p + c]! * px[p + 3]!
            acc[3]! += k * px[p + 3]!
          }
        }
        const o = (y * outW + x) * 4
        if (!(acc[3]! > 0)) continue
        for (let c = 0; c < 3; c++) out[o + c] = Math.min(Math.max(acc[c]! / acc[3]!, 0), 1)
        out[o + 3] = Math.min(acc[3]!, 1)
      }
    }
    px = out
  }
  if (op.matte || FLATTENS.has(format)) {
    for (let i = 0; i < px.length; i += 4) {
      for (let c = 0; c < 3; c++) px[i + c] = px[i + c]! * px[i + 3]! + (1 - px[i + 3]!)
      px[i + 3] = 1
    }
  }
  if (op.convert) {
    const m = mul3(invert3(dst.toXyz), src.toXyz)
    for (let i = 0; i < px.length; i += 4) {
      if (px[i + 3]! * 65535 < 0.5) continue
      const lin = [0, 1, 2].map((c) => src.trc[c]!(px[i + c]!))
      for (let c = 0; c < 3; c++) {
        const v = m[c * 3]! * lin[0]! + m[c * 3 + 1]! * lin[1]! + m[c * 3 + 2]! * lin[2]!
        px[i + c] = inverseCurve(dst.trc[c]!, Math.min(Math.max(v, 0), 1))
      }
    }
  }
  if (format === 'pgm') {
    for (let i = 0; i < px.length; i += 4) {
      const l = 0.3 * px[i]! + 0.59 * px[i + 1]! + 0.11 * px[i + 2]!
      px[i] = px[i + 1] = px[i + 2] = l
    }
  }
  return px
}

const LANES: Readonly<Record<string, number>> = { Gray: 1, GrayA: 2, RGB: 3, RGBA: 4 }

function rgbaSamples(f: FileFacts): Float64Array | null {
  const lanes = LANES[f.channels]
  if (!f.samples || !lanes) return null
  const n = f.width * f.height
  const out = new Float64Array(n * 4)
  const scale = 65535 / f.maxval
  for (let i = 0; i < n; i++) {
    const p = f.samples.subarray(i * lanes, i * lanes + lanes)
    const gray = lanes <= 2
    out[i * 4] = p[0]! * scale
    out[i * 4 + 1] = p[gray ? 0 : 1]! * scale
    out[i * 4 + 2] = p[gray ? 0 : 2]! * scale
    out[i * 4 + 3] = lanes === 2 || lanes === 4 ? p[lanes - 1]! * scale : 65535
  }
  return out
}

async function referenceProfiles(s: WorkerSession): Promise<Profiles> {
  const doc = await s.open(pam16(4, 4, noise(4, 4, 7)))
  await s.commit(doc, [{ op: 'image.assign_profile', args: { profile: 'display-p3' } }])
  const p3 = probeFile('png', (await s.export(doc.id, { format: 'png', convert_srgb: false, embed_profile: true })).bytes).icc
  const srgb = probeFile('png', (await s.export(doc.id, { format: 'png', convert_srgb: true, embed_profile: true })).bytes).icc
  await s.call('document.close', { document_id: doc.id })
  if (!p3 || !srgb) throw new Error('export matrix: the reference exports carry no ICC profile')
  return { p3: p3.bytes, srgb: srgb.bytes }
}

async function detailsFor(s: WorkerSession, profiles: Profiles): Promise<Detail[]> {
  const source = noise(DETAIL_W, DETAIL_H, 91)
  const doc = await s.open(pam16(DETAIL_W, DETAIL_H, source))
  await s.commit(doc, [{ op: 'image.assign_profile', args: { profile: 'display-p3' } }])
  const ramped = await s.open(pam16(RAMP_W, 2, ramp(RAMP_W, 2)))
  await s.commit(ramped, [{ op: 'image.assign_profile', args: { profile: 'display-p3' } }])
  const src = shaper(profiles.p3)
  const dst = shaper(profiles.srgb)
  const out: Detail[] = []
  for (const format of DETAIL_FORMATS) {
    for (const op of OPERATIONS) {
      const payload = { ...exportPayload(format, op, DETAIL_W), ...(op.scale ? { width: 37, height: 29 } : {}) }
      const { result, bytes } = await s.export(doc.id, payload)
      const file = probeFile(format, bytes, rawLayout(format, result, 3, 16))
      const want = reference(source, DETAIL_W, DETAIL_H, op, file.width, file.height, src, dst, format)
      const got = rgbaSamples(file)
      let maxError = 0
      let samples = 0
      if (got) {
        for (let i = 0; i < got.length; i++) {
          if (i % 4 !== 3 && want[i - (i % 4) + 3]! * 65535 < 0.5) continue
          maxError = Math.max(maxError, Math.abs(got[i]! - want[i]! * 65535))
          samples++
        }
      }
      const rampPayload = { ...exportPayload(format, op, RAMP_W), ...(op.scale ? { width: RAMP_W / 2, height: 2 } : { height: 2 }) }
      const rampExport = await s.export(ramped.id, rampPayload)
      const rampFile = probeFile(format, rampExport.bytes, rawLayout(format, rampExport.result, 3, 16))
      const rampGot = rgbaSamples(rampFile)
      const rampWant = reference(ramp(RAMP_W, 2), RAMP_W, 2, op, rampFile.width, 2, src, dst, format)
      const levels = new Set<number>()
      const referenceLevels = new Set<number>()
      for (let x = 0; x < rampFile.width; x++) {
        levels.add(rampGot ? rampGot[x * 4]! : -1)
        referenceLevels.add(Math.round(rampWant[x * 4]! * 65535))
      }
      const wantIcc = !HOLDS_ICC.has(format) ? null : op.convert ? profiles.srgb : profiles.p3
      const iccMatches = wantIcc === null ? file.icc === null : sameBytes(file.icc?.bytes, wantIcc)
      const written = result.written as Json
      out.push({
        format,
        op,
        file,
        requested: `16 位，${op.convert ? 'sRGB' : 'Display P3'}`,
        receiptChannels: written.channels as string,
        receiptSize: [result.width as number, result.height as number],
        iccMatches,
        maxError,
        samples,
        lowBytes: lowShare(file) ?? 0,
        levels: levels.size,
        referenceLevels: referenceLevels.size,
      })
    }
  }
  await s.call('document.close', { document_id: doc.id })
  await s.call('document.close', { document_id: ramped.id })
  return out
}

export async function runExportMatrix(worker: WorkerClient): Promise<MatrixResult> {
  const s = new WorkerSession(worker)
  const profiles = await referenceProfiles(s)
  const cells: Cell[] = []
  for (const mode of MODES) for (const depth of [16, 8]) cells.push(...(await cellsFor(s, mode, depth, profiles)))
  return { cells, details: await detailsFor(s, profiles) }
}

function cellText(c: Cell): string {
  const bits = c.file.bits < c.depth && c.file.bits < 16 ? `${c.file.bits}（已申报）` : String(c.file.bits)
  return `${bits}，${shortProfile(c.file.icc?.name ?? null)}${c.problems.length ? ' ✗' : ''}`
}

const HEADER_FIELD: Readonly<Record<string, string>> = { png: 'IHDR', tiff: 'BitsPerSample', ppm: 'MAXVAL', pgm: 'MAXVAL', pam: 'MAXVAL', raw: '回执' }

export function renderExportMatrix(r: MatrixResult): string {
  const lines: string[] = [BEGIN, '']
  const failures = r.cells.filter((c) => c.problems.length > 0).length
  lines.push(
    [
      `下表由 \`bun tools/export-matrix.ts\` 生成：${r.cells.length} 次导出，每次读回写出的文件，比较申请值、回执与文件；`,
      `${failures === 0 ? '全部一致' : `${failures} 次不一致（✗）`}。`,
      '单元格是文件里的每通道位深与嵌入的配置文件；“已申报”指写入前的预检对话框列出了“16 bits per channel saved as 8”。',
      '每次还核对回执的通道布局与文件一致、嵌入的 ICC 与内置的 sRGB 或 Display P3 逐字节相同、文件尺寸与回执相同。',
      `源文档 ${W} × ${H}，Display P3，16 位样本的高低字节不同；8 位文档由它转换而来。`,
    ].join(''),
    '',
    `| 模式 | 位深 | 格式 | ${OPERATIONS.map((o) => o.label).join(' | ')} |`,
    `|---|---|---|${OPERATIONS.map(() => '---|').join('')}`,
  )
  for (const mode of MODES) {
    for (const depth of [16, 8]) {
      for (const format of FORMATS[mode]) {
        const row = OPERATIONS.map((op) => r.cells.find((c) => c.mode === mode && c.depth === depth && c.format === format && c.op.id === op.id))
        lines.push(`| ${mode === 'RGB' ? 'RGB' : '灰度'} | ${depth} | ${format.toUpperCase()} | ${row.map((c) => (c ? cellText(c) : '不适用')).join(' | ')} |`)
      }
    }
  }
  lines.push(
    '',
    [
      `逐项读回（RGB 16 位、Display P3 文档，${DETAIL_W} × ${DETAIL_H} 噪声图，缩放到 37 × 29；色阶一列是 4096 级的 16 位渐变经同样操作后的级数）。`,
      `误差是逐样本对 float64 参考的最大绝对误差，单位 LSB16，上限 ${TOLERANCE}；参考链只写公式，配置文件取自写出的 ICC，不调用 Worker 的代码。`,
      'PPM、PGM、Raw 没有 alpha，参考链在缩放之后、转换之前铺白底，与显式的铺底同一步；PGM 的灰度是转换后 0.30 R + 0.59 G + 0.11 B 一次取整。',
    ].join(''),
    '',
    '| 格式 | 操作 | 申请 | 文件头位深 | 颜色类型 | ICC | 其他颜色块 | 误差 | 用到低字节的颜色样本 | 色阶（参考） |',
    '|---|---|---|---|---|---|---|---|---|---|',
  )
  for (const d of r.details) {
    const other = d.file.chunks.filter((c) => c === 'cICP' || c === 'sRGB' || c === 'gAMA' || c === 'cHRM')
    const cells = [
      d.format.toUpperCase(),
      d.op.label,
      d.requested,
      `${HEADER_FIELD[d.format] ?? ''} ${d.file.bits}`,
      d.file.channels,
      d.file.icc ? `${d.file.icc.where}：${d.file.icc.name}` : '无',
      other.length ? other.join('、') : '无',
      `${d.maxError.toFixed(3)}（${d.samples} 个样本）`,
      `${(d.lowBytes * 100).toFixed(1)} %`,
      `${d.levels}（${d.referenceLevels}）`,
    ]
    lines.push(`| ${cells.join(' | ')} |`)
  }
  lines.push('', END)
  return lines.join('\n')
}

export function matrixProblems(r: MatrixResult): string[] {
  const out = r.cells.flatMap((c) => c.problems.map((p) => `${c.mode} ${c.depth}-bit ${c.format} ${c.op.id}: ${p}`))
  for (const d of r.details) {
    if (d.file.bits !== 16) out.push(`detail ${d.format} ${d.op.id}: ${d.file.bits}-bit file`)
    if (d.samples === 0) out.push(`detail ${d.format} ${d.op.id}: no samples compared`)
    if (!(d.maxError <= TOLERANCE)) out.push(`detail ${d.format} ${d.op.id}: max error ${d.maxError.toFixed(3)} LSB16 above ${TOLERANCE}`)
    if (d.receiptChannels !== d.file.channels) out.push(`detail ${d.format} ${d.op.id}: receipt says ${d.receiptChannels}, file has ${d.file.channels}`)
    if (d.receiptSize[0] !== d.file.width || d.receiptSize[1] !== d.file.height) out.push(`detail ${d.format} ${d.op.id}: file size differs from the receipt`)
    const [rw, rh] = d.op.scale ? [37, 29] : [DETAIL_W, DETAIL_H]
    if (d.file.width !== rw || d.file.height !== rh) out.push(`detail ${d.format} ${d.op.id}: file is ${d.file.width} x ${d.file.height}, requested ${rw} x ${rh}`)
    if (!d.iccMatches) out.push(`detail ${d.format} ${d.op.id}: embedded ICC is not the requested profile byte for byte`)
    if (d.levels * 10 < d.referenceLevels * 9) out.push(`detail ${d.format} ${d.op.id}: ${d.levels} ramp levels, reference ${d.referenceLevels}`)
  }
  return out
}

export function replaceExportMatrix(doc: string, matrix: string): string | null {
  const begin = doc.indexOf(BEGIN)
  const end = doc.indexOf(END)
  if (begin < 0 || end < begin) return null
  return doc.slice(0, begin) + matrix + doc.slice(end + END.length)
}
