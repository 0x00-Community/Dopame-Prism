import { inflateSync } from 'node:zlib'

export interface IccFacts {
  readonly where: string
  readonly name: string
  readonly bytes: Uint8Array
}

export interface FileFacts {
  readonly width: number
  readonly height: number
  readonly bits: number
  readonly channels: string
  readonly icc: IccFacts | null
  readonly chunks: readonly string[]
  readonly samples: Uint16Array | null
  readonly maxval: number
}

const ascii = (b: Uint8Array, at: number, n: number) => String.fromCharCode(...b.subarray(at, at + n))
const be16 = (b: Uint8Array, at: number) => (b[at]! << 8) | b[at + 1]!
const be32 = (b: Uint8Array, at: number) => ((b[at]! << 24) | (b[at + 1]! << 16) | (b[at + 2]! << 8) | b[at + 3]!) >>> 0
const le16 = (b: Uint8Array, at: number) => b[at]! | (b[at + 1]! << 8)
const le32 = (b: Uint8Array, at: number) => (b[at]! | (b[at + 1]! << 8) | (b[at + 2]! << 16) | (b[at + 3]! << 24)) >>> 0

export function iccDescription(icc: Uint8Array): string {
  const count = be32(icc, 128)
  for (let i = 0; i < count; i++) {
    const at = 132 + i * 12
    if (ascii(icc, at, 4) !== 'desc') continue
    const off = be32(icc, at + 4)
    const type = ascii(icc, off, 4)
    if (type === 'desc') return ascii(icc, off + 12, be32(icc, off + 8) - 1)
    if (type === 'mluc') {
      const len = be32(icc, off + 20)
      const start = off + be32(icc, off + 24)
      let s = ''
      for (let k = 0; k + 1 < len; k += 2) s += String.fromCharCode(be16(icc, start + k))
      return s
    }
  }
  return ''
}

function icc(where: string, bytes: Uint8Array): IccFacts {
  return { where, name: iccDescription(bytes), bytes }
}

function paeth(a: number, b: number, c: number): number {
  const p = a + b - c
  const pa = Math.abs(p - a)
  const pb = Math.abs(p - b)
  const pc = Math.abs(p - c)
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c
}

const PNG_TYPES: Readonly<Record<number, [string, number]>> = { 0: ['Gray', 1], 2: ['RGB', 3], 3: ['Indexed', 1], 4: ['GrayA', 2], 6: ['RGBA', 4] }

function probePng(b: Uint8Array): FileFacts {
  const width = be32(b, 16)
  const height = be32(b, 20)
  const bits = b[24]!
  const [channels, lanes] = PNG_TYPES[b[25]!] ?? ['?', 0]
  const chunks: string[] = []
  const idat: Uint8Array[] = []
  let profile: IccFacts | null = null
  for (let at = 8; at + 12 <= b.length; ) {
    const len = be32(b, at)
    const type = ascii(b, at + 4, 4)
    const data = b.subarray(at + 8, at + 8 + len)
    chunks.push(type)
    if (type === 'IDAT') idat.push(data)
    if (type === 'iCCP') {
      const nul = data.indexOf(0)
      profile = icc('iCCP', new Uint8Array(inflateSync(data.subarray(nul + 2))))
    }
    at += 12 + len
  }
  let samples: Uint16Array | null = null
  if (b[25] !== 3 && lanes > 0) {
    const raw = new Uint8Array(inflateSync(Buffer.concat(idat)))
    const bpp = (lanes * bits) / 8
    const line = width * bpp
    const rows = new Uint8Array(line * height)
    for (let y = 0; y < height; y++) {
      const f = raw[y * (line + 1)]!
      const src = raw.subarray(y * (line + 1) + 1, (y + 1) * (line + 1))
      const out = rows.subarray(y * line, (y + 1) * line)
      const up = y > 0 ? rows.subarray((y - 1) * line, y * line) : null
      for (let i = 0; i < line; i++) {
        const a = i >= bpp ? out[i - bpp]! : 0
        const u = up ? up[i]! : 0
        const c = up && i >= bpp ? up[i - bpp]! : 0
        const pred = f === 1 ? a : f === 2 ? u : f === 3 ? (a + u) >> 1 : f === 4 ? paeth(a, u, c) : 0
        out[i] = (src[i]! + pred) & 255
      }
    }
    samples = new Uint16Array(width * height * lanes)
    for (let i = 0; i < samples.length; i++) samples[i] = bits === 16 ? be16(rows, i * 2) : rows[i]!
  }
  return { width, height, bits, channels, icc: profile, chunks, samples, maxval: bits === 16 ? 65535 : 255 }
}

function probeTiff(b: Uint8Array): FileFacts {
  const little = b[0] === 0x49
  const u16 = (at: number) => (little ? le16(b, at) : be16(b, at))
  const u32 = (at: number) => (little ? le32(b, at) : be32(b, at))
  const ifd = u32(4)
  const tags = new Map<number, { type: number; count: number; at: number }>()
  for (let i = 0; i < u16(ifd); i++) {
    const at = ifd + 2 + i * 12
    tags.set(u16(at), { type: u16(at + 2), count: u32(at + 4), at: at + 8 })
  }
  const value = (tag: number, k = 0): number => {
    const t = tags.get(tag)
    if (!t) return 0
    const size = t.type === 3 ? 2 : 4
    const at = t.count * size > 4 ? u32(t.at) + k * size : t.at + k * size
    return t.type === 3 ? u16(at) : u32(at)
  }
  const width = value(256)
  const height = value(257)
  const lanes = value(277) || 1
  const bits = value(258)
  const extra = value(338)
  const photometric = value(262)
  const colour = photometric === 2 ? 'RGB' : photometric === 1 ? 'Gray' : `photometric ${photometric}`
  const channels = colour + (lanes > (photometric === 2 ? 3 : 1) ? (extra === 2 ? 'A' : 'a') : '')
  const iccTag = tags.get(34675)
  const profile = iccTag ? icc('tag 34675', b.subarray(u32(iccTag.at), u32(iccTag.at) + iccTag.count)) : null
  let samples: Uint16Array | null = null
  if (value(259) === 1 && tags.get(273)?.count === 1) {
    const at = value(273)
    samples = new Uint16Array(width * height * lanes)
    for (let i = 0; i < samples.length; i++) samples[i] = bits === 16 ? u16(at + i * 2) : b[at + i]!
  }
  return { width, height, bits, channels, icc: profile, chunks: [...tags.keys()].map(String), samples, maxval: bits === 16 ? 65535 : 255 }
}

function probePnm(b: Uint8Array): FileFacts {
  const magic = ascii(b, 0, 2)
  let at = 2
  const header: Record<string, string> = {}
  const words: string[] = []
  if (magic === 'P7') {
    for (;;) {
      const end = b.indexOf(10, at + 1)
      const line = ascii(b, at + 1, end - at - 1).trim()
      at = end
      if (line === 'ENDHDR') break
      const [k, ...v] = line.split(/\s+/)
      header[k!] = v.join(' ')
    }
    at += 1
  } else {
    const need = magic === 'P4' || magic === 'P1' ? 2 : 3
    while (words.length < need) {
      while (/\s/.test(String.fromCharCode(b[at]!))) at++
      let w = ''
      while (!/\s/.test(String.fromCharCode(b[at]!))) w += String.fromCharCode(b[at++]!)
      words.push(w)
    }
    at += 1
  }
  const width = Number(magic === 'P7' ? header.WIDTH : words[0])
  const height = Number(magic === 'P7' ? header.HEIGHT : words[1])
  const maxval = magic === 'P4' || magic === 'P1' ? 1 : Number(magic === 'P7' ? header.MAXVAL : words[2])
  const lanes = magic === 'P7' ? Number(header.DEPTH) : magic === 'P6' || magic === 'P3' ? 3 : 1
  const tuple = header.TUPLTYPE === 'RGB_ALPHA' ? 'RGBA' : header.TUPLTYPE === 'GRAYSCALE_ALPHA' ? 'GrayA' : (header.TUPLTYPE ?? '?')
  const channels = magic === 'P7' ? tuple : magic === 'P6' ? 'RGB' : magic === 'P5' ? 'Gray' : 'Bitmap'
  const bits = maxval === 1 ? 1 : maxval > 255 ? 16 : 8
  let samples: Uint16Array | null = null
  if (magic === 'P5' || magic === 'P6' || magic === 'P7') {
    samples = new Uint16Array(width * height * lanes)
    for (let i = 0; i < samples.length; i++) samples[i] = maxval > 255 ? be16(b, at + i * 2) : b[at + i]!
  }
  return { width, height, bits, channels, icc: null, chunks: [magic], samples, maxval }
}

function probeJpeg(b: Uint8Array): FileFacts {
  let width = 0
  let height = 0
  let bits = 0
  let lanes = 0
  const parts: Uint8Array[] = []
  const chunks: string[] = []
  for (let at = 2; at + 4 <= b.length; ) {
    const marker = b[at + 1]!
    const len = be16(b, at + 2)
    chunks.push(`FF${marker.toString(16).toUpperCase()}`)
    if (marker === 0xe2 && ascii(b, at + 4, 11) === 'ICC_PROFILE') parts.push(b.subarray(at + 18, at + 2 + len))
    if (marker >= 0xc0 && marker <= 0xc3) {
      bits = b[at + 4]!
      height = be16(b, at + 5)
      width = be16(b, at + 7)
      lanes = b[at + 9]!
    }
    if (marker === 0xda) break
    at += 2 + len
  }
  const profile = parts.length ? icc('APP2', new Uint8Array(Buffer.concat(parts))) : null
  return { width, height, bits, channels: lanes === 3 ? 'RGB' : lanes === 1 ? 'Gray' : `${lanes} components`, icc: profile, chunks, samples: null, maxval: 255 }
}

function probeGif(b: Uint8Array): FileFacts {
  const packed = b[10]!
  const bits = (packed & 0x80) !== 0 ? ((packed >> 4) & 7) + 1 : 0
  return { width: le16(b, 6), height: le16(b, 8), bits, channels: 'Indexed', icc: null, chunks: [ascii(b, 0, 6)], samples: null, maxval: 255 }
}

function probeBmp(b: Uint8Array): FileFacts {
  const bpp = le16(b, 28)
  const channels = bpp === 32 ? 'RGBA' : bpp === 24 ? 'RGB' : `${bpp} bpp`
  const bits = bpp === 32 || bpp === 24 ? 8 : bpp
  return { width: le32(b, 18), height: Math.abs(le32(b, 22) | 0), bits, channels, icc: null, chunks: ['BM'], samples: null, maxval: 255 }
}

function probeTga(b: Uint8Array): FileFacts {
  const type = b[2]! & 7
  const bpp = b[16]!
  const gray = type === 3
  return {
    width: le16(b, 12),
    height: le16(b, 14),
    bits: gray ? 8 : bpp === 16 ? 5 : 8,
    channels: gray ? 'Gray' : bpp === 32 ? 'RGBA' : 'RGB',
    icc: null,
    chunks: [`type ${b[2]}`],
    samples: null,
    maxval: 255,
  }
}

const PSD_MODES: Readonly<Record<number, string>> = { 0: 'Bitmap', 1: 'Gray', 2: 'Indexed', 3: 'RGB', 4: 'CMYK', 8: 'Duotone', 9: 'Lab' }

function probePsd(b: Uint8Array): FileFacts {
  const colorLen = be32(b, 26)
  let at = 30 + colorLen
  const end = at + 4 + be32(b, at)
  at += 4
  let profile: IccFacts | null = null
  const chunks: string[] = []
  while (at + 12 <= end) {
    const id = be16(b, at + 4)
    const nameLen = b[at + 6]!
    const pad = (nameLen + 1) % 2 === 0 ? nameLen + 1 : nameLen + 2
    const sizeAt = at + 6 + pad
    const size = be32(b, sizeAt)
    chunks.push(String(id))
    if (id === 1039) profile = icc('resource 1039', b.subarray(sizeAt + 4, sizeAt + 4 + size))
    at = sizeAt + 4 + size + (size % 2)
  }
  const channels = PSD_MODES[be16(b, 24)] ?? '?'
  return { width: be32(b, 18), height: be32(b, 14), bits: be16(b, 22), channels, icc: profile, chunks, samples: null, maxval: 65535 }
}

export interface RawLayout {
  readonly width: number
  readonly height: number
  readonly channels: number
  readonly bits: number
}

function probeRaw(b: Uint8Array, layout: RawLayout): FileFacts {
  const { width, height, channels, bits } = layout
  const n = width * height
  const bytes = bits / 8
  if (b.length !== n * channels * bytes) throw new Error(`raw: ${b.length} bytes, expected ${n * channels * bytes}`)
  const samples = new Uint16Array(n * channels)
  for (let i = 0; i < samples.length; i++) samples[i] = bits === 16 ? be16(b, i * 2) : b[i]!
  const kind = channels === 1 ? 'Gray' : channels === 3 ? 'RGB' : `${channels} channels`
  return { width, height, bits, channels: kind, icc: null, chunks: [], samples, maxval: bits === 16 ? 65535 : 255 }
}

export function probeFile(format: string, bytes: Uint8Array, raw?: RawLayout): FileFacts {
  switch (format) {
    case 'png':
      return probePng(bytes)
    case 'tiff':
      return probeTiff(bytes)
    case 'pbm':
    case 'pgm':
    case 'ppm':
    case 'pam':
      return probePnm(bytes)
    case 'jpeg':
      return probeJpeg(bytes)
    case 'gif':
      return probeGif(bytes)
    case 'bmp':
      return probeBmp(bytes)
    case 'tga':
      return probeTga(bytes)
    case 'psd':
    case 'psb':
      return probePsd(bytes)
    case 'raw':
      if (!raw) throw new Error('raw needs a layout')
      return probeRaw(bytes, raw)
  }
  throw new Error(`no probe for ${format}`)
}
