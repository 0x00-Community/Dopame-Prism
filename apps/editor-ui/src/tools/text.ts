import type { Rect, Rgb } from '../core/types.ts'

export type TextAlign = 'left' | 'center' | 'right'
export type TextStyle = 'Regular' | 'Bold' | 'Italic' | 'Bold Italic'

export interface TextSpec {
  readonly content: string
  readonly font: string
  readonly size: number
  readonly color: Rgb
  readonly x: number
  readonly y: number
  readonly align: TextAlign
  readonly leading: number
  readonly antialias: boolean
}

export const FONTS: readonly string[] = ['Helvetica', 'Arial', 'Times New Roman', 'Georgia', 'Courier New', 'Menlo', 'PingFang SC', 'Hiragino Sans GB', 'Songti SC']

const STYLE_PREFIX: Record<TextStyle, string> = { Regular: '', Bold: 'bold ', Italic: 'italic ', 'Bold Italic': 'bold italic ' }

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

export interface TextLayout {
  readonly lines: readonly string[]
  readonly widths: readonly number[]
  readonly ascent: number
  readonly descent: number
  readonly width: number
}

let measurer: CanvasRenderingContext2D | null = null

export function layout(spec: TextSpec, scale = 1): TextLayout {
  measurer ??= document.createElement('canvas').getContext('2d')
  const ctx = measurer!
  ctx.font = cssFont(spec, scale)
  const lines = spec.content.split('\n')
  const widths = lines.map((l) => ctx.measureText(l).width)
  const m = ctx.measureText('Mg')
  return { lines, widths, ascent: m.fontBoundingBoxAscent || spec.size * scale * 0.8, descent: m.fontBoundingBoxDescent || spec.size * scale * 0.2, width: Math.max(0, ...widths) }
}

export function lineStart(spec: TextSpec, width: number, scale = 1): number {
  const x = spec.x * scale
  return spec.align === 'left' ? x : spec.align === 'center' ? x - width / 2 : x - width
}

export function bounds(spec: TextSpec): Rect {
  const l = layout(spec)
  const pad = Math.ceil(spec.size * 0.35)
  const x0 = Math.floor(lineStart(spec, l.width) - pad)
  const y0 = Math.floor(spec.y - l.ascent - pad)
  const x1 = Math.ceil(lineStart(spec, l.width) + l.width + pad)
  const y1 = Math.ceil(spec.y + (l.lines.length - 1) * spec.leading + l.descent + pad)
  return { x: x0, y: y0, w: Math.max(1, x1 - x0), h: Math.max(1, y1 - y0) }
}

export function render(spec: TextSpec): { rect: Rect; rgba: Uint8Array } {
  const rect = bounds(spec)
  const canvas = document.createElement('canvas')
  canvas.width = rect.w
  canvas.height = rect.h
  const ctx = canvas.getContext('2d')!
  ctx.clearRect(0, 0, rect.w, rect.h)
  ctx.font = cssFont(spec)
  ctx.fillStyle = `rgb(${spec.color[0]}, ${spec.color[1]}, ${spec.color[2]})`
  ctx.textBaseline = 'alphabetic'
  ctx.textAlign = spec.align
  spec.content.split('\n').forEach((line, i) => ctx.fillText(line, spec.x - rect.x, spec.y - rect.y + i * spec.leading))
  const data = ctx.getImageData(0, 0, rect.w, rect.h).data
  return { rect, rgba: new Uint8Array(data.buffer, data.byteOffset, data.byteLength) }
}
