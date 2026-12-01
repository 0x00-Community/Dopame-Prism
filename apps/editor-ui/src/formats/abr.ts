export interface AbrTip {
  readonly key: string
  readonly name: string
  readonly w: number
  readonly h: number
  readonly data: Uint8Array
  readonly diameter: number | null
  readonly spacing: number | null
}

export interface AbrResult {
  readonly version: string
  readonly tips: readonly AbrTip[]
  readonly notes: readonly string[]
}

type DescValue = number | string | boolean | DescObject | readonly DescValue[] | null

interface DescObject {
  readonly cls: string
  readonly items: Readonly<Record<string, DescValue>>
}

class Reader {
  pos = 0
  constructor(readonly b: Uint8Array) {}
  get left(): number {
    return this.b.length - this.pos
  }
  need(n: number): void {
    if (n < 0 || this.pos + n > this.b.length) throw new Error('the file ends early')
  }
  u8(): number {
    this.need(1)
    return this.b[this.pos++]!
  }
  u16(): number {
    this.need(2)
    const v = (this.b[this.pos]! << 8) | this.b[this.pos + 1]!
    this.pos += 2
    return v
  }
  u32(): number {
    this.need(4)
    const v = ((this.b[this.pos]! << 24) >>> 0) + (this.b[this.pos + 1]! << 16) + (this.b[this.pos + 2]! << 8) + this.b[this.pos + 3]!
    this.pos += 4
    return v
  }
  i32(): number {
    return this.u32() | 0
  }
  f64(): number {
    this.need(8)
    const v = new DataView(this.b.buffer, this.b.byteOffset + this.pos, 8).getFloat64(0, false)
    this.pos += 8
    return v
  }
  tag(): string {
    this.need(4)
    const s = String.fromCharCode(...this.b.subarray(this.pos, this.pos + 4))
    this.pos += 4
    return s
  }
  bytes(n: number): Uint8Array {
    this.need(n)
    const out = this.b.subarray(this.pos, this.pos + n)
    this.pos += n
    return out
  }
  skip(n: number): void {
    this.need(n)
    this.pos += n
  }
  unicode(): string {
    const n = this.u32()
    this.need(n * 2)
    let s = ''
    for (let i = 0; i < n; i++) s += String.fromCharCode(this.u16())
    return s.replace(/\0+$/, '')
  }
  key(): string {
    const n = this.u32()
    if (n === 0) return this.tag()
    this.need(n)
    return String.fromCharCode(...this.bytes(n))
  }
}

function descValue(r: Reader, type: string, depth: number): DescValue {
  switch (type) {
    case 'Objc':
    case 'GlbO':
      return descriptor(r, depth + 1)
    case 'VlLs': {
      const n = r.u32()
      const out: DescValue[] = []
      for (let i = 0; i < n; i++) out.push(descValue(r, r.tag(), depth + 1))
      return out
    }
    case 'TEXT':
      return r.unicode()
    case 'UntF':
      r.tag()
      return r.f64()
    case 'doub':
      return r.f64()
    case 'long':
      return r.i32()
    case 'comp':
      r.skip(8)
      return null
    case 'bool':
      return r.u8() !== 0
    case 'enum':
      r.key()
      return r.key()
    case 'type':
    case 'GlbC':
      r.unicode()
      return r.key()
    case 'tdta':
    case 'alis':
    case 'Pth ':
      r.skip(r.u32())
      return null
    case 'UnFl': {
      r.tag()
      const n = r.u32()
      r.skip(n * 8)
      return null
    }
    default:
      throw new Error(`descriptor type '${type}' is not read`)
  }
}

function descriptor(r: Reader, depth = 0): DescObject {
  if (depth > 32) throw new Error('descriptor nesting is too deep')
  r.unicode()
  const cls = r.key()
  const n = r.u32()
  const items: Record<string, DescValue> = {}
  for (let i = 0; i < n; i++) {
    const k = r.key()
    items[k] = descValue(r, r.tag(), depth)
  }
  return { cls, items }
}

function packbitsRows(r: Reader, w: number, h: number, bpp: number): Uint8Array {
  const lengths: number[] = []
  for (let y = 0; y < h; y++) lengths.push(r.u16())
  const rowBytes = w * bpp
  const out = new Uint8Array(rowBytes * h)
  for (let y = 0; y < h; y++) {
    const row = r.bytes(lengths[y]!)
    let i = 0
    let o = y * rowBytes
    const end = o + rowBytes
    while (i < row.length && o < end) {
      const n = row[i++]!
      if (n < 128) {
        const count = Math.min(n + 1, end - o, row.length - i)
        out.set(row.subarray(i, i + count), o)
        i += n + 1
        o += count
      } else if (n > 128) {
        const count = Math.min(257 - n, end - o)
        out.fill(row[i++] ?? 0, o, o + count)
        o += count
      }
    }
  }
  return out
}

function sampledTip(r: Reader, sub: number, end: number): Omit<AbrTip, 'name' | 'diameter' | 'spacing'> {
  const start = r.pos
  const keyLen = r.u8()
  const key = String.fromCharCode(...r.bytes(keyLen))
  r.pos = start + (sub === 1 ? 47 : 301)
  const top = r.i32()
  const left = r.i32()
  const bottom = r.i32()
  const right = r.i32()
  const depth = r.u16()
  const compression = r.u8()
  const w = right - left
  const h = bottom - top
  if (w <= 0 || h <= 0 || w > 10000 || h > 10000) throw new Error(`tip size ${w} x ${h} is out of range`)
  if (depth !== 8 && depth !== 16) throw new Error(`tip depth ${depth} is not read`)
  const bpp = depth / 8
  const raw = compression === 0 ? r.bytes(w * h * bpp) : packbitsRows(r, w, h, bpp)
  if (r.pos > end) throw new Error('a tip runs past its record')
  const data = new Uint8Array(w * h)
  for (let i = 0; i < w * h; i++) data[i] = raw[i * bpp]!
  return { key, w, h, data }
}

function section(r: Reader, name: string): { start: number; end: number } | null {
  r.pos = 4
  while (r.left >= 12) {
    const sig = r.tag()
    if (sig !== '8BIM') return null
    const tag = r.tag()
    const size = r.u32()
    const start = r.pos
    if (tag === name) return { start, end: Math.min(start + size, r.b.length) }
    r.pos = Math.min(start + size + ((4 - (size % 4)) % 4), r.b.length)
  }
  return null
}

const DYNAMICS = ['useTipDynamics', 'useScatter', 'dualBrush', 'useTexture', 'usePaintDynamics', 'useColorDynamics', 'Wtdg', 'Nose', 'Rpt ', 'brushPose']

const num = (v: DescValue | undefined): number | null => (typeof v === 'number' && Number.isFinite(v) ? v : null)

export function parseAbr(bytes: Uint8Array): AbrResult {
  const r = new Reader(bytes)
  const version = r.u16()
  const sub = r.u16()
  if (version !== 6 && version !== 7 && version !== 10) throw new Error(`ABR version ${version} is not supported (only Photoshop 7 and later, versions 6 / 10)`)
  if (sub !== 1 && sub !== 2) throw new Error(`ABR ${version}.${sub} is not supported`)
  const notes: string[] = []
  const samp = section(r, 'samp')
  if (!samp) throw new Error('the file has no sampled brushes')
  const raw: Omit<AbrTip, 'name' | 'diameter' | 'spacing'>[] = []
  r.pos = samp.start
  while (r.pos + 4 <= samp.end) {
    const size = r.u32()
    const end = r.pos + size
    if (size === 0 || end > samp.end) break
    try {
      raw.push(sampledTip(r, sub, end))
    } catch (e) {
      notes.push(`tip ${raw.length + 1} skipped: ${(e as Error).message}`)
    }
    r.pos = end + ((4 - (size % 4)) % 4)
  }
  const meta = new Map<string, { name: string; diameter: number | null; spacing: number | null }>()
  const desc = section(r, 'desc')
  if (desc) {
    try {
      r.pos = desc.start + 4
      const top = descriptor(r)
      const list = top.items['Brsh']
      const presets = Array.isArray(list) ? list : []
      const dynamics = new Set<string>()
      for (const p of presets) {
        if (!p || typeof p !== 'object' || Array.isArray(p)) continue
        const o = p as DescObject
        const tip = o.items['Brsh']
        const t = tip && typeof tip === 'object' && !Array.isArray(tip) ? (tip as DescObject) : null
        for (const k of DYNAMICS) if (o.items[k] === true) dynamics.add(k)
        const key = t && typeof t.items['sampledData'] === 'string' ? (t.items['sampledData'] as string) : null
        if (!key) continue
        const spacing = num(t?.items['Spcn'])
        meta.set(key, { name: typeof o.items['Nm  '] === 'string' ? (o.items['Nm  '] as string) : '', diameter: num(t?.items['Dmtr']), spacing: spacing === null ? null : spacing / 100 })
      }
      if (dynamics.size) notes.push(`brush dynamics not imported (${[...dynamics].sort().join(', ')}); only the tip, size and spacing are kept`)
    } catch (e) {
      notes.push(`brush names and spacing not read: ${(e as Error).message}`)
    }
  } else notes.push('no brush descriptor: names and spacing use defaults')
  const tips = raw.map((t, i) => {
    const m = meta.get(t.key)
    return { ...t, name: m?.name || `Sampled Brush ${i + 1}`, diameter: m?.diameter ?? null, spacing: m?.spacing ?? null }
  })
  return { version: `${version}.${sub}`, tips, notes }
}
