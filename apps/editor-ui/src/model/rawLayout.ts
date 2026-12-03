export type RawByteOrder = 'mac' | 'ibm'

export interface RawLayout {
  readonly width: number
  readonly height: number
  readonly channels: number
  readonly depth: 8 | 16
  readonly interleaved: boolean
  readonly byteOrder: RawByteOrder
  readonly header: number
}

export interface RawWire {
  readonly width: number
  readonly height: number
  readonly channels: number
  readonly depth: 8 | 16
  readonly interleaved: boolean
  readonly byte_order: RawByteOrder
  readonly header: number
}

export const RAW_MAX_CHANNELS = 56
export const RAW_MAX_SIDE = 16384

export function isRawName(name: string): boolean {
  return /\.raw$/i.test(name)
}

export function rawBytes(l: RawLayout): number {
  return l.header + l.width * l.height * l.channels * (l.depth / 8)
}

export function rawProblem(fileSize: number, l: RawLayout): string | null {
  if (![l.width, l.height, l.channels, l.header].every(Number.isInteger)) return 'Enter whole numbers.'
  if (l.width < 1 || l.height < 1 || l.width > RAW_MAX_SIDE || l.height > RAW_MAX_SIDE) return `Width and height must be 1 to ${RAW_MAX_SIDE} pixels.`
  if (l.channels < 1 || l.channels > RAW_MAX_CHANNELS) return `Count must be 1 to ${RAW_MAX_CHANNELS} channels.`
  if (l.header < 0) return 'The header cannot be negative.'
  const need = rawBytes(l)
  if (need > fileSize) return `This layout needs ${need.toLocaleString('en-US')} bytes, but the file has ${fileSize.toLocaleString('en-US')}.`
  return null
}

function nearSquare(pixels: number): [number, number] {
  let h = Math.floor(Math.sqrt(pixels))
  while (h > 1 && pixels % h !== 0) h--
  return [pixels / h, h]
}

export function guessRawLayout(fileSize: number, l: RawLayout): RawLayout | null {
  const sample = l.channels * (l.depth / 8)
  if (sample < 1) return null
  if (l.width > 0 && l.height > 0) {
    const header = fileSize - l.width * l.height * sample
    if (header >= 0) return { ...l, header }
  }
  const body = fileSize - Math.max(0, l.header)
  if (body < sample || body % sample !== 0) return null
  const [width, height] = nearSquare(body / sample)
  if (width > RAW_MAX_SIDE || height > RAW_MAX_SIDE) return null
  return { ...l, width, height, header: Math.max(0, l.header) }
}

export function initialRawLayout(fileSize: number): RawLayout {
  const base: RawLayout = { width: 0, height: 0, channels: 1, depth: 8, interleaved: true, byteOrder: 'mac', header: 0 }
  for (const channels of [1, 3]) {
    const square = Math.round(Math.sqrt(fileSize / channels))
    if (square > 0 && square * square * channels === fileSize) return { ...base, channels, width: square, height: square }
  }
  return guessRawLayout(fileSize, base) ?? { ...base, width: 1, height: 1 }
}

export function rawWire(l: RawLayout): RawWire {
  return { width: l.width, height: l.height, channels: l.channels, depth: l.depth, interleaved: l.interleaved, byte_order: l.byteOrder, header: l.header }
}
