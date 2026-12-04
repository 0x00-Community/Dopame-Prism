import type { Rect, TextAntialias, TextStyle, TextSpec } from '../model/types.ts'
import { isWarped, warpMapper, warpPixels } from '../model/geometry/warpStyles.ts'
import { CLASSIC_STYLES } from '../model/fontMenu.ts'
import { call } from '../platform/rpc.ts'

export type { TextAlign, TextStyle, TextSpec } from '../model/types.ts'

const STYLE_PREFIX: Readonly<Record<string, string>> = { regular: '', bold: 'bold ', italic: 'italic ', 'bold italic': 'bold italic ' }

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
  const prefix = STYLE_PREFIX[style.trim().toLowerCase()]
  return prefix === undefined ? `"${family}" ${style.trim()}` : `${prefix}"${family}"`
}

export function parseFont(font: string): { family: string; style: TextStyle } {
  const quote = font.indexOf('"')
  const last = font.lastIndexOf('"')
  if (quote < 0) return { family: font, style: 'Regular' }
  const family = font.slice(quote + 1, last > quote ? last : undefined)
  const named = last > quote ? font.slice(last + 1).trim() : ''
  const classic = CLASSIC_STYLES.find((c) => c.toLowerCase() === named.toLowerCase())
  if (named) return { family, style: classic ?? named }
  const prefix = font.slice(0, quote).trim().toLowerCase()
  const bold = prefix.includes('bold')
  const italic = prefix.includes('italic')
  return { family, style: bold && italic ? 'Bold Italic' : bold ? 'Bold' : italic ? 'Italic' : 'Regular' }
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
  readonly features?: readonly (readonly string[])[]
  readonly overflow?: boolean
  readonly path_carets?: readonly number[]
  readonly path_length?: number
}

export interface LaidOut {
  readonly layout: TextLayout
  readonly rgba: Uint8Array
}

export async function layoutText(spec: TextSpec, scale = 1, raster = false, clip?: Rect): Promise<LaidOut> {
  const reply = await call<Omit<TextLayout, 'scale'>>('text.layout', { text: spec, scale, raster, ...(clip ? { clip } : {}) })
  return { layout: { ...reply.result, scale }, rgba: reply.bin }
}

const featureCache = new Map<string, Promise<readonly string[]>>()

export function fontFeatures(font: string): Promise<readonly string[]> {
  const known = featureCache.get(font)
  if (known) return known
  const probe: TextSpec = { content: 'x', font, size: 12, color: [0, 0, 0], x: 0, y: 0, align: 'left', leading: 14, antialias: true }
  const asked = layoutText(probe).then(
    (r) => r.layout.features?.[0] ?? [],
    () => {
      featureCache.delete(font)
      return []
    },
  )
  featureCache.set(font, asked)
  return asked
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
  if (spec.box) return { x: spec.x, y: spec.y, w: spec.box.w, h: spec.box.h }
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
    const wrapped = e === line.end && l.lines.some((other) => other !== line && other.start === line.end)
    const p0 = l.carets[s] ?? 0
    const p1 = wrapped ? (l.vertical ? line.baseline : line.x) + line.width : (l.carets[Math.max(s, e)] ?? p0)
    if (l.vertical) out.push({ x: line.x - line.ascent, y: Math.min(p0, p1), w: line.ascent + line.descent, h: Math.abs(p1 - p0) })
    else out.push({ x: Math.min(p0, p1), y: line.baseline - line.ascent, w: Math.max(Math.abs(p1 - p0), b > line.end && e >= line.end ? 4 : 0), h: line.ascent + line.descent })
  }
  return out
}

export type Segment = readonly [number, number, number, number]

export function pathCaret(l: TextLayout, index: number): Segment | null {
  const pc = l.path_carets
  const line = l.lines[0]
  if (!pc || pc.length < 3 || !line) return null
  const i = Math.max(0, Math.min(index, pc.length / 3 - 1))
  const x = pc[3 * i]!
  const y = pc[3 * i + 1]!
  const c = Math.cos(pc[3 * i + 2]!)
  const s = Math.sin(pc[3 * i + 2]!)
  if (l.vertical) {
    const u0 = line.x - line.ascent
    const u1 = line.x + line.descent
    return [x + u0 * c, y + u0 * s, x + u1 * c, y + u1 * s]
  }
  const v0 = line.baseline - line.ascent
  const v1 = line.baseline + line.descent
  return [x - v0 * s, y + v0 * c, x - v1 * s, y + v1 * c]
}

export function pathSelection(l: TextLayout, start: number, end: number): (readonly [Segment, Segment])[] {
  const out: (readonly [Segment, Segment])[] = []
  for (let i = Math.min(start, end); i < Math.max(start, end); i++) {
    const a = pathCaret(l, i)
    const b = pathCaret(l, i + 1)
    if (a && b) out.push([a, b])
  }
  return out
}

export type CaretKey = 'ArrowUp' | 'ArrowDown' | 'ArrowLeft' | 'ArrowRight'

function lineIndexOf(l: TextLayout, index: number): number {
  let at = 0
  l.lines.forEach((line, i) => {
    if (line.start <= index) at = i
  })
  return at
}

export function verticalCaretMove(l: TextLayout, content: string, index: number, key: CaretKey): number {
  const n = content.length
  const step = (d: number) => {
    let j = Math.max(0, Math.min(n, index + d))
    const code = content.charCodeAt(j)
    if (j > 0 && j < n && code >= 0xdc00 && code <= 0xdfff) j += d
    return j
  }
  if (key === 'ArrowUp') return step(-1)
  if (key === 'ArrowDown') return step(1)
  const from = lineIndexOf(l, index)
  const to = key === 'ArrowLeft' ? from + 1 : from - 1
  const line = l.lines[from]
  const target = l.lines[to]
  if (!line || !target) return key === 'ArrowLeft' ? n : 0
  const offset = (l.carets[index] ?? line.baseline) - line.baseline
  let best = target.start
  let gap = Infinity
  for (let i = target.start; i <= target.end; i++) {
    const d = Math.abs((l.carets[i] ?? target.baseline) - target.baseline - offset)
    if (d < gap) {
      gap = d
      best = i
    }
  }
  return best
}

export function imeAnchor(l: TextLayout | undefined, spec: TextSpec, index: number): { x: number; y: number } {
  const along = l ? pathCaret(l, index) : null
  if (l && along) return { x: along[2] / l.scale, y: along[3] / l.scale }
  if (!l || !spec.vertical || l.lines.length === 0) return { x: spec.x, y: spec.y }
  const at = caretAt(l, index)
  return { x: (at.x + (at.across ?? 0)) / l.scale, y: at.top / l.scale }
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
