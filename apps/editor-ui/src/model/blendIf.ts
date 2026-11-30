import type { BlendIfChannel, BlendIfWire, BlendRangeWire } from './types.ts'

export const BLEND_IF_CHANNELS: readonly BlendIfChannel[] = ['gray', 'red', 'green', 'blue']

export const FULL_RANGE: BlendRangeWire = [0, 0, 255, 255]

export type BlendIfSide = 'this' | 'under'

export function rangeOf(bi: BlendIfWire | null | undefined, channel: BlendIfChannel, side: BlendIfSide): BlendRangeWire {
  return bi?.[channel]?.[side] ?? FULL_RANGE
}

export function isFullRange(r: BlendRangeWire): boolean {
  return r[0] === 0 && r[1] === 0 && r[2] === 255 && r[3] === 255
}

export function blendIfDefault(bi: BlendIfWire | null | undefined): boolean {
  return BLEND_IF_CHANNELS.every((c) => isFullRange(rangeOf(bi, c, 'this')) && isFullRange(rangeOf(bi, c, 'under')))
}

export function withRange(bi: BlendIfWire | null | undefined, channel: BlendIfChannel, side: BlendIfSide, range: BlendRangeWire): BlendIfWire | null {
  const out: Record<string, { this?: BlendRangeWire; under?: BlendRangeWire }> = {}
  for (const c of BLEND_IF_CHANNELS) {
    const t = c === channel && side === 'this' ? range : rangeOf(bi, c, 'this')
    const u = c === channel && side === 'under' ? range : rangeOf(bi, c, 'under')
    if (isFullRange(t) && isFullRange(u)) continue
    out[c] = { ...(isFullRange(t) ? {} : { this: t }), ...(isFullRange(u) ? {} : { under: u }) }
  }
  return Object.keys(out).length ? (out as BlendIfWire) : null
}

export function packRange(r: BlendRangeWire): number {
  return (r[0] | (r[1] << 8) | (r[2] << 16) | (r[3] << 24)) >>> 0
}

export function packBlendIf(bi: BlendIfWire | null | undefined): number[] | undefined {
  if (blendIfDefault(bi)) return undefined
  return [...BLEND_IF_CHANNELS.map((c) => packRange(rangeOf(bi, c, 'this'))), ...BLEND_IF_CHANNELS.map((c) => packRange(rangeOf(bi, c, 'under')))]
}

export function blendIfGray(r: number, g: number, b: number): number {
  return Math.floor((30 * r + 59 * g + 11 * b + 49) / 100)
}

export function rangeWeight(r: BlendRangeWire, v: number): number {
  if (v < r[0] || v > r[3]) return 0
  let k = 1
  if (v < r[1]) k = (v - r[0] + 1) / (r[1] - r[0] + 1)
  if (v > r[2]) k *= (r[3] - v + 1) / (r[3] - r[2] + 1)
  return k
}

export type BlendHandle = 'black-lo' | 'black-hi' | 'white-lo' | 'white-hi'

export function dragHandle(r: BlendRangeWire, handle: BlendHandle, value: number, split: boolean): BlendRangeWire {
  const v = Math.max(0, Math.min(255, Math.round(value)))
  let [bl, bh, wl, wh] = r
  if (handle === 'black-lo' || handle === 'black-hi') {
    const joined = bl === bh
    if (joined && !split) {
      bl = bh = Math.min(v, wl)
    } else if (handle === 'black-lo') {
      bl = Math.min(v, bh)
    } else {
      bh = Math.max(bl, Math.min(v, wl))
    }
  } else {
    const joined = wl === wh
    if (joined && !split) {
      wl = wh = Math.max(v, bh)
    } else if (handle === 'white-hi') {
      wh = Math.max(v, wl)
    } else {
      wl = Math.min(wh, Math.max(v, bh))
    }
  }
  return [bl, bh, wl, wh]
}

export function formatRange(lo: number, hi: number): string {
  return lo === hi ? `${lo}` : `${lo} / ${hi}`
}
