import type { Rect, TextAntialias, TextStyle, TextSpec } from '../model/types.ts'
import { isWarped, warpMapper, warpPixels } from '../model/geometry/warpStyles.ts'
import { call } from '../platform/rpc.ts'

export type { TextAlign, TextStyle, TextSpec } from '../model/types.ts'

export const FONTS: readonly string[] = ['Helvetica', 'Arial', 'Times New Roman', 'Georgia', 'Courier New', 'Menlo', 'PingFang SC', 'Hiragino Sans GB', 'Songti SC']

const STYLE_PREFIX: Record<TextStyle, string> = { Regular: '', Bold: 'bold ', Italic: 'italic ', 'Bold Italic': 'bold italic ' }

export type AntialiasMode = 'none' | TextAntialias

export const ANTIALIAS_MODES: readonly { readonly id: AntialiasMode; readonly label: string }[] = [
  { id: 'none', label: 'None' },
  { id: 'sharp', label: 'Sharp' },
  { id: 'crisp', label: 'Crisp' },
  { id: 'strong', label: 'Strong' },
  { id: 'smooth', label: 'Smooth' },
]

export function antialiasOf(spec: { readonly antialias: boolean; readonly aa?: TextAntialias }): AntialiasMode {
  return spec.antialias === false ? 'none' : (spec.aa ?? 'smooth')
}

export function antialiasPatch(mode: AntialiasMode): { antialias: boolean; aa?: TextAntialias } {
  return mode === 'none' ? { antialias: false } : { antialias: true, aa: mode }
}

export function fontString(family: string, style: TextStyle): string {
  return `${STYLE_PREFIX[style]}"${family}"`
}

export function parseFont(font: string): { family: string; style: TextStyle } {
  const quote = font.indexOf('"')
  const prefix = quote >= 0 ? font.slice(0, quote).trim() : ''
  const family = quote >= 0 ? font.slice(quote + 1, font.lastIndexOf('"')) : font
  const style: TextStyle = prefix === 'bold italic' ? 'Bold Italic' : prefix === 'bold' ? 'Bold' : prefix === 'italic' ? 'Italic' : 'Regular'
  return { family, style }
}

export interface TextLine {
  readonly start: number
  readonly end: number
  readonly x: number
  readonly baseline: number
  readonly ascent: number
  readonly descent: number
  readonly width: number
}

export interface TextLayout {
  readonly vertical: boolean
  readonly lines: readonly TextLine[]
  readonly carets: readonly number[]
  readonly missing: readonly number[]
  readonly bounds: Rect
  readonly rect?: Rect
  readonly scale: number
}

export interface LaidOut {
  readonly layout: TextLayout
  readonly rgba: Uint8Array
}

export async function layoutText(spec: TextSpec, scale = 1, raster = false, clip?: Rect): Promise<LaidOut> {
  const reply = await call<Omit<TextLayout, 'scale'>>('text.layout', { text: spec, scale, raster, ...(clip ? { clip } : {}) })
  return { layout: { ...reply.result, scale }, rgba: reply.bin }
}

const cache = new Map<string, TextLayout>()

export function knownLayout(spec: TextSpec): TextLayout | undefined {
  return cache.get(JSON.stringify(spec))
}

export function rememberLayout(spec: TextSpec, layout: TextLayout): void {
  if (layout.scale !== 1) return
  if (cache.size > 64) cache.clear()
  cache.set(JSON.stringify(spec), layout)
}

export function bounds(spec: TextSpec): Rect {
  if (spec.box && !spec.vertical) return { x: spec.x, y: spec.y, w: spec.box.w, h: spec.box.h }
  const known = knownLayout(spec)
  if (known) {
    const b = known.bounds
    return { x: Math.floor(b.x), y: Math.floor(b.y), w: Math.max(1, Math.ceil(b.w)), h: Math.max(1, Math.ceil(b.h)) }
  }
  return { x: spec.x, y: Math.floor(spec.y - spec.size), w: Math.max(1, spec.size), h: Math.ceil(spec.size * 1.2) }
}

function lineOf(l: TextLayout, index: number): TextLine {
  let line = l.lines[0]!
  for (const candidate of l.lines) if (candidate.start <= index) line = candidate
  return line
}

export function caretAt(l: TextLayout, index: number): { x: number; top: number; bottom: number; across?: number } {
  const line = lineOf(l, index)
  const at = l.carets[Math.max(0, Math.min(index, l.carets.length - 1))] ?? 0
  if (l.vertical) return { x: line.x - line.ascent, top: at, bottom: at, across: line.ascent + line.descent }
  return { x: at, top: line.baseline - line.ascent, bottom: line.baseline + line.descent }
}

export function selectionRects(l: TextLayout, start: number, end: number): Rect[] {
  const a = Math.min(start, end)
  const b = Math.max(start, end)
  const out: Rect[] = []
  if (b <= a) return out
  for (const line of l.lines) {
    const s = Math.max(a, line.start)
    const e = Math.min(b, line.end)
    if (e <= s && !(a <= line.end && b > line.end)) continue
    const p0 = l.carets[s] ?? 0
    const p1 = l.carets[Math.max(s, e)] ?? p0
    if (l.vertical) out.push({ x: line.x - line.ascent, y: Math.min(p0, p1), w: line.ascent + line.descent, h: Math.abs(p1 - p0) })
    else out.push({ x: Math.min(p0, p1), y: line.baseline - line.ascent, w: Math.max(Math.abs(p1 - p0), b > line.end && e >= line.end ? 4 : 0), h: line.ascent + line.descent })
  }
  return out
}

export async function render(spec: TextSpec): Promise<{ rect: Rect; rgba: Uint8Array }> {
  const { layout, rgba } = await layoutText(spec, 1, true)
  rememberLayout(spec, layout)
  const rect = layout.rect ?? { x: spec.x, y: spec.y, w: 0, h: 0 }
  if (isWarped(spec.warp) && rect.w > 0 && rect.h > 0) {
    const src = new Uint8ClampedArray(rgba.buffer, rgba.byteOffset, rgba.byteLength)
    const warped = warpPixels(src, rect.w, rect.h, warpMapper(spec.warp, rect.w, rect.h), 64)
    if (spec.antialias === false) {
      for (let i = 3; i < warped.data.length; i += 4) warped.data[i] = warped.data[i]! >= 128 ? 255 : 0
    }
    return { rect: { x: rect.x + warped.ox, y: rect.y + warped.oy, w: warped.w, h: warped.h }, rgba: new Uint8Array(warped.data.buffer) }
  }
  return { rect, rgba }
}

export function needsPagePixels(spec: TextSpec): boolean {
  return isWarped(spec.warp)
}
