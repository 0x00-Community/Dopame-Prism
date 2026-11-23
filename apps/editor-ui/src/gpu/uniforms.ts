import type { Adjustment, StrokeStyle } from '../core/types.ts'
import { ADJUST_CODES } from './layout.ts'

export function grayOf(c: readonly [number, number, number]): number {
  return Math.fround((299 * c[0] + 587 * c[1] + 114 * c[2]) / 255000)
}

// `lutBase`: where a curves adjustment's table starts in the LUT buffer (b.x).
// Stroke modes in the shaders' applyStroke: 1 paint, 2 erase, 3 paint keeping alpha.
export function strokeCode(stroke: StrokeStyle): number {
  // Smudge writes the layer itself as it goes (#encodeSmudge); nothing to overlay.
  if (stroke.tool === 'smudge') return 0
  if (stroke.tool === 'eraser') return 2
  if (stroke.tool === 'clone') return 4
  const tone = { dodge: 5, burn: 6, saturate: 7, desaturate: 8, blur: 9, sharpen: 10 } as const
  if (stroke.tool in tone) return tone[stroke.tool as keyof typeof tone]
  return stroke.lockAlpha ? 3 : 1
}

// The stroke's colour uniform; the tone tools carry their range in .r instead.
export function strokeColor(stroke: StrokeStyle): number[] {
  if (stroke.toneRange !== undefined) return [stroke.toneRange, 0, 0, 1]
  return [stroke.color[0] / 255, stroke.color[1] / 255, stroke.color[2] / 255, 1]
}

export function adjustUniform(adj: Adjustment, lutBase = 0): { code: number; a: number[]; b: number[] } {
  const p = adj.params
  if (adj.kind === 'threshold') return { code: ADJUST_CODES.threshold, a: [p.level ?? 128, 0, 0, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'levels') {
    const a = [(p.in_black ?? 0) / 255, (p.in_white ?? 255) / 255, p.gamma ?? 1, (p.out_black ?? 0) / 255]
    return { code: ADJUST_CODES.levels, a, b: [(p.out_white ?? 255) / 255, 0, 0, 0] }
  }
  if (adj.kind === 'brightness_contrast') {
    const contrast = p.contrast ?? 0
    const k = contrast >= 0 ? 1 / (1 - contrast / 101) : 1 + contrast / 100
    return { code: ADJUST_CODES.brightness_contrast, a: [(p.brightness ?? 0) / 255, k, 0, 0], b: [0, 0, 0, 0] }
  }
  if (adj.kind === 'posterize') return { code: ADJUST_CODES.posterize, a: [p.levels ?? 4, 0, 0, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'hue_saturation') {
    return { code: ADJUST_CODES.hue_saturation, a: [p.hue ?? 0, (p.saturation ?? 0) / 100, (p.lightness ?? 0) / 100, 0], b: [0, 0, 0, 0] }
  }
  if (adj.kind === 'exposure') return { code: ADJUST_CODES.exposure, a: [p.exposure ?? 0, p.offset ?? 0, p.gamma ?? 1, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'vibrance') return { code: ADJUST_CODES.vibrance, a: [(p.vibrance ?? 0) / 100, (p.saturation ?? 0) / 100, 0, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'color_balance') return { code: ADJUST_CODES.color_balance, a: [p.preserve ?? 1, 0, 0, 0], b: [lutBase, 0, 0, 0] }
  if (adj.kind === 'black_white') {
    const w = (k: string, d: number) => (p[k] ?? d) / 100
    return { code: ADJUST_CODES.black_white, a: [w('reds', 40), w('yellows', 60), w('greens', 40), w('cyans', 60)], b: [w('blues', 20), w('magentas', 80), 0, 0] }
  }
  if (adj.kind === 'gradient_map') {
    const c = (k: string, d: number) => (p[k] ?? d) / 255
    return { code: ADJUST_CODES.gradient_map, a: [c('from_r', 0), c('from_g', 0), c('from_b', 0), 0], b: [c('to_r', 255), c('to_g', 255), c('to_b', 255), 0] }
  }
  if (adj.kind === 'photo_filter') {
    const c = (k: string, d: number) => (p[k] ?? d) / 255
    return { code: ADJUST_CODES.photo_filter, a: [c('filter_r', 236), c('filter_g', 138), c('filter_b', 0), (p.density ?? 25) / 100], b: [0, p.preserve ?? 1, 0, 0] }
  }
  // Channel Mixer: its 12 weights are in the LUT buffer (adjustTable).
  if (adj.kind === 'replace_color') {
    return { code: ADJUST_CODES.replace_color, a: [p.color_r ?? 0, p.color_g ?? 0, p.color_b ?? 0, p.fuzziness ?? 40], b: [p.hue ?? 0, (p.saturation ?? 0) / 100, (p.lightness ?? 0) / 100, 0] }
  }
  // Selective Color: its 36 changes are in the LUT buffer; a.x is Relative.
  if (adj.kind === 'selective_color') return { code: ADJUST_CODES.selective_color, a: [p.relative ?? 1, 0, 0, 0], b: [lutBase, 0, 0, 0] }
  if (adj.kind === 'channel_mixer') return { code: ADJUST_CODES.channel_mixer, a: [p.monochrome ?? 0, 0, 0, 0], b: [lutBase, 0, 0, 0] }
  return { code: ADJUST_CODES[adj.kind], a: [0, 0, 0, 0], b: [lutBase, 0, 0, 0] }
}
