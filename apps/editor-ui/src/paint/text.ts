import { canvasMaxSide } from '../platform/canvasLimits.ts'
import type { Rect, TextAntialias, TextStyle, TextSpec } from '../model/types.ts'
import { isWarped, warpMapper, warpPixels } from '../model/geometry/warpStyles.ts'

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

const curves = new Map<TextAntialias, Uint8Array>()

export function aaCurve(mode: TextAntialias): Uint8Array {
  const known = curves.get(mode)
  if (known) return known
  const lut = new Uint8Array(256)
  for (let i = 0; i < 256; i++) {
    const a = i / 255
    const v = mode === 'sharp' ? (a - 0.5) * 1.7 + 0.5 : mode === 'crisp' ? (a - 0.5) * 1.3 + 0.5 : mode === 'strong' ? 1 - (1 - a) ** 2.2 : a
    lut[i] = Math.round(Math.min(1, Math.max(0, v)) * 255)
  }
  lut[0] = 0
  curves.set(mode, lut)
  return lut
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

export function cssFont(spec: Pick<TextSpec, 'font' | 'size'>, scale = 1): string {
  const { family, style } = parseFont(spec.font)
  return `${STYLE_PREFIX[style]}${spec.size * scale}px "${family}"`
}

export interface TextLine {
  readonly text: string
  readonly start: number
  readonly width: number
  readonly x: number
  readonly baseline: number
  readonly gap: number
}

export interface TextLayout {
  readonly lines: readonly TextLine[]
  readonly ascent: number
  readonly descent: number
  readonly width: number
  readonly step?: number
}

let measurer: CanvasRenderingContext2D | null = null

function context(spec: TextSpec, scale: number): CanvasRenderingContext2D {
  measurer ??= document.createElement('canvas').getContext('2d')
  const ctx = measurer!
  ctx.font = cssFont(spec, scale)
  return ctx
}

function trackingPx(spec: TextSpec, scale: number): number {
  return ((spec.tracking ?? 0) / 1000) * spec.size * scale
}

let spacing: boolean | null = null

export function canvasSpacing(): boolean {
  if (spacing !== null) return spacing
  const c = document.createElement('canvas').getContext('2d')
  let ok = !!c && 'letterSpacing' in c && 'wordSpacing' in c
  if (ok && c) {
    c.font = '20px sans-serif'
    const plain = c.measureText('ab').width
    c.letterSpacing = '10px'
    ok = c.letterSpacing === '10px' && Math.abs(c.measureText('ab').width - plain - 20) < 0.5
  }
  spacing = ok
  return ok
}

function measureWith(ctx: CanvasRenderingContext2D, text: string, track: number): number {
  if (text.length === 0) return 0
  if (track === 0 || !canvasSpacing()) return ctx.measureText(text).width + track * text.length
  ctx.letterSpacing = `${track}px`
  const width = ctx.measureText(text).width
  ctx.letterSpacing = '0px'
  return width
}

function wrap(ctx: CanvasRenderingContext2D, paragraph: string, start: number, max: number, track: number): Array<{ text: string; start: number; last: boolean }> {
  const out: Array<{ text: string; start: number; last: boolean }> = []
  const fits = (text: string) => measureWith(ctx, text, track) <= max
  let line = ''
  let lineAt = 0
  let at = 0
  for (const raw of paragraph.split(' ')) {
    let word = raw
    let wordAt = at
    at += raw.length + 1
    const candidate = line === '' ? word : `${line} ${word}`
    if (fits(candidate)) {
      if (line === '') lineAt = wordAt
      line = candidate
      continue
    }
    if (line !== '') out.push({ text: line, start: start + lineAt, last: false })
    while (word.length > 1 && !fits(word)) {
      let k = 1
      while (k < word.length && fits(word.slice(0, k + 1))) k++
      out.push({ text: word.slice(0, k), start: start + wordAt, last: false })
      word = word.slice(k)
      wordAt += k
    }
    line = word
    lineAt = wordAt
  }
  out.push({ text: line, start: start + lineAt, last: true })
  return out
}

function verticalLayout(spec: TextSpec, scale: number): TextLayout {
  const em = spec.size * scale
  const step = em + trackingPx(spec, scale)
  const leading = spec.leading * scale
  let offset = 0
  const lines = spec.content.split('\n').map((column, i): TextLine => {
    const line = { text: column, start: offset, width: column.length * step, x: spec.x * scale - i * leading, baseline: spec.y * scale, gap: 0 }
    offset += column.length + 1
    return line
  })
  return { lines, ascent: em / 2, descent: em / 2, width: Math.max(0, ...lines.map((l) => l.width)), step }
}

export function layout(spec: TextSpec, scale = 1): TextLayout {
  if (spec.vertical) return verticalLayout(spec, scale)
  const ctx = context(spec, scale)
  const track = trackingPx(spec, scale)
  const m = ctx.measureText('Mg')
  const ascent = m.fontBoundingBoxAscent || spec.size * scale * 0.8
  const descent = m.fontBoundingBoxDescent || spec.size * scale * 0.2
  const leading = spec.leading * scale
  const box = spec.box ? { w: spec.box.w * scale, h: spec.box.h * scale } : null
  const raw: Array<{ text: string; start: number; last: boolean }> = []
  let offset = 0
  for (const paragraph of spec.content.split('\n')) {
    if (box) raw.push(...wrap(ctx, paragraph, offset, box.w, track))
    else raw.push({ text: paragraph, start: offset, last: true })
    offset += paragraph.length + 1
  }
  const x0 = spec.x * scale
  const y0 = spec.y * scale + (box ? ascent : 0)
  const lines = raw.map((r, i): TextLine => {
    const width = measureWith(ctx, r.text, track)
    const spaces = (r.text.match(/ /g) ?? []).length
    const justify = !!box && !!spec.justify && !r.last && spaces > 0
    const gap = justify ? (box!.w - width) / spaces : 0
    const span = justify ? box!.w : width
    const x = box
      ? spec.align === 'left' || justify
        ? x0
        : spec.align === 'center'
          ? x0 + (box.w - span) / 2
          : x0 + box.w - span
      : spec.align === 'left'
        ? x0
        : spec.align === 'center'
          ? x0 - span / 2
          : x0 - span
    return { text: r.text, start: r.start, width: span, x, baseline: y0 + i * leading, gap }
  })
  return { lines, ascent, descent, width: Math.max(0, ...lines.map((l) => l.width)) }
}

export function lineStart(spec: TextSpec, width: number, scale = 1): number {
  const x = spec.x * scale
  return spec.align === 'left' ? x : spec.align === 'center' ? x - width / 2 : x - width
}

export function bounds(spec: TextSpec): Rect {
  const pad = Math.ceil(spec.size * 0.35)
  if (spec.vertical) {
    const l = layout(spec)
    const x0 = Math.floor(Math.min(...l.lines.map((line) => line.x)) - spec.size / 2 - pad)
    const x1 = Math.ceil(spec.x + spec.size / 2 + pad)
    const y1 = Math.ceil(spec.y + Math.max(spec.size, l.width) + pad)
    return { x: x0, y: Math.floor(spec.y - pad), w: Math.max(1, x1 - x0), h: Math.max(1, y1 - Math.floor(spec.y - pad)) }
  }
  if (spec.box) {
    return { x: Math.floor(spec.x - pad), y: Math.floor(spec.y - pad), w: Math.ceil(spec.box.w + 2 * pad), h: Math.ceil(spec.box.h + 2 * pad) }
  }
  const l = layout(spec)
  const x0 = Math.floor(Math.min(...l.lines.map((line) => line.x)) - pad)
  const y0 = Math.floor(spec.y - l.ascent - pad)
  const x1 = Math.ceil(Math.max(...l.lines.map((line) => line.x + line.width)) + pad)
  const y1 = Math.ceil(spec.y + (l.lines.length - 1) * spec.leading + l.descent + pad)
  return { x: x0, y: y0, w: Math.max(1, x1 - x0), h: Math.max(1, y1 - y0) }
}

export function caretAt(spec: TextSpec, l: TextLayout, index: number, scale = 1): { x: number; baseline: number; across?: number } {
  if (spec.vertical) {
    let line = l.lines[0]!
    for (const candidate of l.lines) if (candidate.start <= index) line = candidate
    const em = spec.size * scale
    return { x: line.x - em / 2, baseline: line.baseline + Math.max(0, index - line.start) * (l.step ?? em), across: em }
  }
  const ctx = context(spec, scale)
  const track = trackingPx(spec, scale)
  let line = l.lines[0]!
  for (const candidate of l.lines) if (candidate.start <= index) line = candidate
  const before = line.text.slice(0, Math.max(0, index - line.start))
  const spaces = (before.match(/ /g) ?? []).length
  return { x: line.x + measureWith(ctx, before, track) + spaces * line.gap, baseline: line.baseline }
}

export function drawText(ctx: CanvasRenderingContext2D, spec: TextSpec, l: TextLayout, scale: number, ox: number, oy: number): void {
  const track = trackingPx(spec, scale)
  ctx.save()
  if (spec.box) {
    ctx.beginPath()
    ctx.rect(spec.x * scale + ox, spec.y * scale + oy, spec.box.w * scale, spec.box.h * scale)
    ctx.clip()
  }
  ctx.font = cssFont(spec, scale)
  if (spec.vertical) {
    const em = spec.size * scale
    ctx.textBaseline = 'middle'
    ctx.textAlign = 'center'
    for (const line of l.lines) {
      for (let k = 0; k < line.text.length; k++) ctx.fillText(line.text[k]!, line.x + ox, line.baseline + oy + k * (l.step ?? em) + em / 2)
    }
    ctx.restore()
    return
  }
  ctx.textBaseline = 'alphabetic'
  ctx.textAlign = 'left'
  for (const line of l.lines) {
    if (track === 0 && line.gap === 0) {
      ctx.fillText(line.text, line.x + ox, line.baseline + oy)
      continue
    }
    if (canvasSpacing()) {
      ctx.letterSpacing = `${track}px`
      ctx.wordSpacing = `${line.gap}px`
      ctx.fillText(line.text, line.x + ox, line.baseline + oy)
      continue
    }
    let x = line.x + ox
    for (const ch of line.text) {
      ctx.fillText(ch, x, line.baseline + oy)
      x += ctx.measureText(ch).width + track + (ch === ' ' ? line.gap : 0)
    }
  }
  ctx.restore()
}

export function render(spec: TextSpec): { rect: Rect; rgba: Uint8Array } {
  const rect = bounds(spec)
  const data = new Uint8ClampedArray(Math.max(0, rect.w) * Math.max(0, rect.h) * 4)
  const lines = layout(spec)
  const canvas = document.createElement('canvas')
  const tile = canvasMaxSide()
  for (let ty = 0; ty < rect.h; ty += tile) {
    for (let tx = 0; tx < rect.w; tx += tile) {
      const tw = Math.min(tile, rect.w - tx)
      const th = Math.min(tile, rect.h - ty)
      canvas.width = tw
      canvas.height = th
      const ctx = canvas.getContext('2d')!
      ctx.clearRect(0, 0, tw, th)
      ctx.fillStyle = `rgb(${spec.color[0]}, ${spec.color[1]}, ${spec.color[2]})`
      drawText(ctx, spec, lines, 1, -rect.x - tx, -rect.y - ty)
      const pixels = ctx.getImageData(0, 0, tw, th).data
      for (let y = 0; y < th; y++) data.set(pixels.subarray(y * tw * 4, (y + 1) * tw * 4), ((ty + y) * rect.w + tx) * 4)
    }
  }
  if (spec.antialias === false) {
    for (let i = 3; i < data.length; i += 4) data[i] = data[i]! >= 128 ? 255 : 0
  } else if (spec.aa && spec.aa !== 'smooth') {
    const lut = aaCurve(spec.aa)
    for (let i = 3; i < data.length; i += 4) data[i] = lut[data[i]!]!
  }
  if (isWarped(spec.warp) && rect.w > 0 && rect.h > 0) {
    const warped = warpPixels(data, rect.w, rect.h, warpMapper(spec.warp, rect.w, rect.h), 64)
    if (spec.antialias === false) {
      for (let i = 3; i < warped.data.length; i += 4) warped.data[i] = warped.data[i]! >= 128 ? 255 : 0
    }
    return { rect: { x: rect.x + warped.ox, y: rect.y + warped.oy, w: warped.w, h: warped.h }, rgba: new Uint8Array(warped.data.buffer) }
  }
  return { rect, rgba: new Uint8Array(data.buffer, data.byteOffset, data.byteLength) }
}
