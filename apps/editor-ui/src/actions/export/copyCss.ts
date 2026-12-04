import { knownLayout, layoutText, parseFont, rememberLayout, render, type TextSpec } from '../../paint/text.ts'
import { styleTraits } from '../../model/fontMenu.ts'
import { triangleOutline } from '../../model/shapeOutline.ts'
import { store } from '../../state/store.ts'
import type { LayerNode, Rgb3, ShapeSpecWire, Subpath } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'
import { notify } from '../../state/notify.ts'
import { rgbToHex } from '../../model/color.ts'
import { styleAt } from '../../model/textRuns.ts'

const cssWeight = (w: number): string => (w === 700 ? 'bold' : String(w))

function hex(c: Rgb3): string {
  return rgbToHex(c.map(Math.round))
}

function rgba(c: Rgb3, a: number): string {
  return a >= 1 ? hex(c) : `rgba(${Math.round(c[0])}, ${Math.round(c[1])}, ${Math.round(c[2])}, ${+a.toFixed(2)})`
}

function slug(name: string): string {
  return (
    name
      .toLowerCase()
      .replace(/[^a-z0-9]+/g, '-')
      .replace(/^-+|-+$/g, '') || 'layer'
  )
}

function shadow(n: LayerNode): string | null {
  const d = n.style?.drop_shadow
  if (!d?.enabled) return null
  const a = (d.angle * Math.PI) / 180
  const x = Math.round(-Math.cos(a) * d.distance)
  const y = Math.round(Math.sin(a) * d.distance)
  return `${x}px ${y}px ${Math.round(d.size)}px ${rgba(d.color, d.opacity)}`
}

export function gradientCss(f: Extract<NonNullable<LayerNode['fill_layer']>, { kind: 'gradient' }>): string {
  const pct = (at: number) => `${+(at <= 1 ? at * 100 : (at / 4096) * 100).toFixed(1)}%`
  let stops = f.stops?.length
    ? f.stops.map((st) => `${hex(st.color)} ${pct(st.at)}`)
    : [`${rgba(f.from, f.from_opacity ?? 1)} 0%`, `${rgba(f.to, f.to_opacity ?? 1)} 100%`]
  if (f.reverse) stops = stops.slice().reverse().map((st) => st.replace(/ ([\d.]+)%$/, (_, v) => ` ${+(100 - parseFloat(v)).toFixed(1)}%`))
  return f.style === 'radial' ? `radial-gradient(circle, ${stops.join(', ')})` : `linear-gradient(${+(90 - f.angle).toFixed(2)}deg, ${stops.join(', ')})`
}

export function layerCss(n: LayerNode): string {
  const b = n.content_bounds ?? n.bounds
  const lines = [`.${slug(n.name)} {`, '  position: absolute;', `  left: ${b.x}px;`, `  top: ${b.y}px;`, `  width: ${b.w}px;`, `  height: ${b.h}px;`]
  if (n.opacity < 1) lines.push(`  opacity: ${+n.opacity.toFixed(2)};`)
  const fl = n.fill_layer
  if (fl?.kind === 'solid') lines.push(`  background-color: ${hex(fl.color)};`)
  if (fl?.kind === 'gradient') lines.push(`  background: ${gradientCss(fl)};`)
  const s = n.shape
  if (s) {
    if (s.fill) lines.push(`  background-color: ${hex(s.fill)};`)
    if (s.kind === 'ellipse') lines.push('  border-radius: 50%;')
    else if (s.kind === 'rounded_rect' && s.radius) lines.push(`  border-radius: ${Math.round(s.radius)}px;`)
    else if (s.kind === 'triangle') lines.push('  clip-path: polygon(50% 0, 100% 100%, 0 100%);')
    if (s.stroke) lines.push(`  border: ${s.stroke.width}px ${s.stroke.dash?.length ? 'dashed' : 'solid'} ${hex(s.stroke.color)};`)
  }
  const t = n.text
  if (t) {
    const f = parseFont(t.font)
    lines.push(`  font-family: "${f.family}";`, `  font-size: ${t.size}px;`, `  line-height: ${t.leading}px;`, `  color: ${hex(t.color)};`)
    const traits = styleTraits(f.style)
    if (traits.weight !== 400) lines.push(`  font-weight: ${cssWeight(traits.weight)};`)
    if (traits.italic) lines.push('  font-style: italic;')
    if (t.align !== 'left') lines.push(`  text-align: ${t.align};`)
    if (t.tracking) lines.push(`  letter-spacing: ${+(t.tracking / 1000).toFixed(3)}em;`)
    lines.push(...typeFeatureCss(t))
  }
  const sh = shadow(n)
  if (sh) lines.push(`  ${t ? 'text-shadow' : 'box-shadow'}: ${sh};`)
  const st = n.style?.stroke
  if (st?.enabled && !s) lines.push(`  outline: ${Math.round(st.size)}px solid ${rgba(st.color, st.opacity)};`)
  lines.push('}')
  return lines.join('\n')
}

const FEATURE_CSS: readonly (readonly [string, string])[] = [
  ['dligatures', '"dlig"'],
  ['swash', '"swsh"'],
  ['stylistic', '"salt"'],
  ['titling', '"titl"'],
  ['ordinals', '"ordn"'],
  ['fractions', '"frac"'],
  ['oldstyle', '"onum"'],
]

function typeFeatureCss(t: TextSpec): string[] {
  const c = styleAt(t, 0) as Record<string, unknown>
  const out: string[] = []
  if (c['caps'] === 'all') out.push('  text-transform: uppercase;')
  if (c['caps'] === 'small') out.push('  font-variant-caps: small-caps;')
  if (c['position'] === 'super' || c['position'] === 'sub') out.push(`  vertical-align: ${c['position']};`, '  font-size: 58.3%;')
  if (c['kerning'] !== undefined && c['kerning'] !== 'metrics') out.push('  font-kerning: none;')
  const features = FEATURE_CSS.filter(([k]) => c[k] === true).map(([, v]) => v)
  if (c['ligatures'] === false) features.push('"liga" 0')
  if (c['contextual'] === false) features.push('"calt" 0')
  if (features.length > 0) out.push(`  font-feature-settings: ${features.join(', ')};`)
  if (t.indent_first) out.push(`  text-indent: ${t.indent_first}px;`)
  if (t.indent_left) out.push(`  padding-left: ${t.indent_left}px;`)
  if (t.indent_right) out.push(`  padding-right: ${t.indent_right}px;`)
  return out
}

function svgShape(s: ShapeSpecWire, opacity: number): string {
  const paint = `fill="${s.fill ? hex(s.fill) : 'none'}"${s.stroke ? ` stroke="${hex(s.stroke.color)}" stroke-width="${s.stroke.width}"` : ''}${opacity < 1 ? ` opacity="${+opacity.toFixed(2)}"` : ''}`
  const rot = s.angle ? ` transform="rotate(${+s.angle.toFixed(2)} ${s.x + s.w / 2} ${s.y + s.h / 2})"` : ''
  if (s.kind === 'ellipse') return `<ellipse cx="${s.x + s.w / 2}" cy="${s.y + s.h / 2}" rx="${s.w / 2}" ry="${s.h / 2}" ${paint}${rot}/>`
  if (s.kind === 'line') return `<line x1="${s.x}" y1="${s.y}" x2="${s.x + s.w}" y2="${s.y + s.h}" stroke="${hex(s.fill ?? s.stroke?.color ?? [0, 0, 0])}" stroke-width="${s.weight ?? 1}"${rot}/>`
  if (s.kind === 'triangle') {
    const pts = triangleOutline(s.x, s.y, s.w, s.h, s.radius ?? 0)
    const list: string[] = []
    for (let i = 0; i + 1 < pts.length; i += 2) list.push(`${+pts[i]!.toFixed(2)},${+pts[i + 1]!.toFixed(2)}`)
    return `<polygon points="${list.join(' ')}" ${paint}${rot}/>`
  }
  if (s.kind === 'polygon') {
    const sides = Math.max(3, s.sides ?? 5)
    const inner = s.star ? 1 - s.star / 100 : 1
    const pts: string[] = []
    const count = s.star ? sides * 2 : sides
    for (let i = 0; i < count; i++) {
      const r = s.star && i % 2 === 1 ? inner : 1
      const a = -Math.PI / 2 + (i * 2 * Math.PI) / count
      pts.push(`${+(s.x + s.w / 2 + (Math.cos(a) * r * s.w) / 2).toFixed(2)},${+(s.y + s.h / 2 + (Math.sin(a) * r * s.h) / 2).toFixed(2)}`)
    }
    return `<polygon points="${pts.join(' ')}" ${paint}${rot}/>`
  }
  const radius = s.kind === 'rounded_rect' && s.radius ? ` rx="${s.radius}"` : ''
  return `<rect x="${s.x}" y="${s.y}" width="${s.w}" height="${s.h}"${radius} ${paint}${rot}/>`
}

const num = (v: number) => +v.toFixed(2)

export function subpathsD(subpaths: readonly Subpath[]): string {
  const parts: string[] = []
  for (const s of subpaths) {
    const a = s.anchors
    if (a.length < 2) continue
    let d = `M${num(a[0]![0])} ${num(a[0]![1])}`
    for (let k = 1; k <= a.length; k++) {
      if (k === a.length && !s.closed) break
      const p = a[k - 1]!
      const q = a[k % a.length]!
      d += ` C${num(p[4])} ${num(p[5])} ${num(q[2])} ${num(q[3])} ${num(q[0])} ${num(q[1])}`
    }
    parts.push(s.closed ? `${d} Z` : d)
  }
  return parts.join(' ')
}

export function svgBounds(n: LayerNode): { x: number; y: number; w: number; h: number } {
  const vm = n.vector_mask
  if (vm && !n.shape && !n.text) {
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (const s of vm.subpaths) {
      for (const a of s.anchors) {
        for (const [x, y] of [
          [a[0], a[1]],
          [a[2], a[3]],
          [a[4], a[5]],
        ] as const) {
          x0 = Math.min(x0, x)
          y0 = Math.min(y0, y)
          x1 = Math.max(x1, x)
          y1 = Math.max(y1, y)
        }
      }
    }
    if (x1 > x0 && y1 > y0) return { x: Math.floor(x0), y: Math.floor(y0), w: Math.ceil(x1) - Math.floor(x0), h: Math.ceil(y1) - Math.floor(y0) }
  }
  const b = n.content_bounds ?? n.bounds
  return { x: b.x, y: b.y, w: Math.max(1, b.w), h: Math.max(1, b.h) }
}

function svgPath(n: LayerNode): string | null {
  const vm = n.vector_mask
  if (!vm || n.fill_layer?.kind !== 'solid') return null
  const d = subpathsD(vm.subpaths)
  if (!d) return null
  const rule = vm.subpaths.some((s) => s.op && s.op !== 'add') ? ' fill-rule="evenodd"' : ''
  return `<path d="${d}" fill="${hex(n.fill_layer.color)}"${rule}${n.opacity < 1 ? ` opacity="${+n.opacity.toFixed(2)}"` : ''}/>`
}

function xml(text: string): string {
  return text.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;')
}

const svgPixels = new Map<string, { rect: { x: number; y: number; w: number; h: number }; rgba: Uint8Array }>()

function imageOnly(spec: TextSpec): boolean {
  return !!(spec.vertical || spec.warp || spec.runs)
}

export async function prepareSvgText(nodes: readonly LayerNode[]): Promise<void> {
  for (const n of nodes) {
    if (!n.text) continue
    const key = JSON.stringify(n.text)
    if (imageOnly(n.text)) {
      if (!svgPixels.has(key)) svgPixels.set(key, await render(n.text))
    } else if (!knownLayout(n.text)) {
      rememberLayout(n.text, (await layoutText(n.text, 1, false)).layout)
    }
  }
}

function svgText(spec: TextSpec, opacity: number): string {
  const fade = opacity < 1 ? ` opacity="${+opacity.toFixed(2)}"` : ''
  if (imageOnly(spec)) {
    const pixels = svgPixels.get(JSON.stringify(spec))
    if (!pixels || pixels.rect.w <= 0 || pixels.rect.h <= 0) return ''
    const { rect, rgba } = pixels
    const canvas = document.createElement('canvas')
    canvas.width = rect.w
    canvas.height = rect.h
    canvas.getContext('2d')!.putImageData(new ImageData(new Uint8ClampedArray(rgba), rect.w, rect.h), 0, 0)
    return `<image x="${rect.x}" y="${rect.y}" width="${rect.w}" height="${rect.h}" href="${canvas.toDataURL('image/png')}"${fade}/>`
  }
  const f = parseFont(spec.font)
  const known = knownLayout(spec)
  let offset = 0
  const lines = known
    ? known.lines.map((l) => ({ x: l.x, baseline: l.baseline, text: spec.content.slice(l.start, l.end) }))
    : spec.content.split('\n').map((text, i) => {
        const line = { x: spec.x, baseline: spec.y + i * spec.leading, text }
        offset += text.length + 1
        return line
      })
  const spacing = spec.tracking ? ` letter-spacing="${num((spec.tracking / 1000) * spec.size)}"` : ''
  const traits = styleTraits(f.style)
  const weight = traits.weight !== 400 ? ` font-weight="${cssWeight(traits.weight)}"` : ''
  const italic = traits.italic ? ' font-style="italic"' : ''
  const anchor = !known && spec.align !== 'left' ? ` text-anchor="${spec.align === 'center' ? 'middle' : 'end'}"` : ''
  const spans = lines.map((l) => `<tspan x="${num(l.x)}" y="${num(l.baseline)}">${xml(l.text)}</tspan>`).join('')
  return `<text font-family="${xml(f.family)}" font-size="${spec.size}" fill="${hex(spec.color)}"${weight}${italic}${spacing}${anchor}${fade} xml:space="preserve">${spans}</text>`
}

let gradientSeq = 0

function svgGradientFill(n: LayerNode, width: number, height: number): string | null {
  const f = n.fill_layer
  if (f?.kind !== 'gradient') return null
  const id = `g${++gradientSeq}`
  const pct = (at: number) => +(at <= 1 ? at * 100 : (at / 4096) * 100).toFixed(1)
  let stops: { at: number; color: string; opacity: number }[] = f.stops?.length
    ? f.stops.map((st) => ({ at: pct(st.at), color: hex(st.color), opacity: 1 }))
    : [
        { at: 0, color: hex(f.from), opacity: f.from_opacity ?? 1 },
        { at: 100, color: hex(f.to), opacity: f.to_opacity ?? 1 },
      ]
  if (f.reverse) stops = stops.map((st) => ({ ...st, at: 100 - st.at })).reverse()
  const tags = stops.map((st) => `<stop offset="${st.at}%" stop-color="${st.color}"${st.opacity < 1 ? ` stop-opacity="${+st.opacity.toFixed(2)}"` : ''}/>`).join('')
  let def: string
  if (f.style === 'radial') {
    def = `<radialGradient id="${id}" gradientUnits="userSpaceOnUse" cx="${width / 2}" cy="${height / 2}" r="${num((Math.hypot(width, height) / 2) * ((f.scale ?? 100) / 100))}">${tags}</radialGradient>`
  } else {
    const a = (f.angle * Math.PI) / 180
    const half = ((Math.abs(Math.cos(a)) * width + Math.abs(Math.sin(a)) * height) / 2) * ((f.scale ?? 100) / 100)
    const cx = width / 2
    const cy = height / 2
    const dx = Math.cos(a) * half
    const dy = -Math.sin(a) * half
    def = `<linearGradient id="${id}" gradientUnits="userSpaceOnUse" x1="${num(cx - dx)}" y1="${num(cy - dy)}" x2="${num(cx + dx)}" y2="${num(cy + dy)}">${tags}</linearGradient>`
  }
  const fade = n.opacity < 1 ? ` opacity="${+n.opacity.toFixed(2)}"` : ''
  const d = n.vector_mask ? subpathsD(n.vector_mask.subpaths) : ''
  const shape = d ? `<path d="${d}" fill="url(#${id})"${fade}/>` : `<rect x="0" y="0" width="${width}" height="${height}" fill="url(#${id})"${fade}/>`
  return `<defs>${def}</defs>${shape}`
}

export function vectorElement(n: LayerNode, width = 0, height = 0): string | null {
  if (n.shape) return svgShape(n.shape, n.opacity)
  if (n.text) return svgText(n.text, n.opacity) || null
  return n.fill_layer?.kind === 'gradient' && width > 0 ? svgGradientFill(n, width, height) : svgPath(n)
}

export function layerId(name: string): string {
  return slug(name)
}

export function layersSvg(nodes: readonly LayerNode[], width: number, height: number, view?: { x: number; y: number; w: number; h: number }): string | null {
  const items = nodes.map((n) => ({ n, el: vectorElement(n, width, height) })).filter((x) => x.el)
  if (items.length === 0) return null
  const body = items.map(({ n, el }) => `  <g id="${slug(n.name)}">${el}</g>`).join('\n')
  const v = view ?? { x: 0, y: 0, w: width, h: height }
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${v.w}" height="${v.h}" viewBox="${v.x} ${v.y} ${v.w} ${v.h}">\n${body}\n</svg>`
}

function selected(): LayerNode[] {
  const doc = store.doc
  if (!doc) return []
  const ids = doc.selectedTop.length ? doc.selectedTop : doc.activeLayerId ? [doc.activeLayerId] : []
  return doc.layers.filter((n) => ids.includes(n.id))
}

export function copyCss(): Promise<void> {
  return guarded(async () => {
    const nodes = selected().reverse()
    if (nodes.length === 0) return
    const css = nodes.map(layerCss).join('\n\n')
    await navigator.clipboard.writeText(css)
    store.set({ status: `Copied CSS for ${nodes.length} layer${nodes.length === 1 ? '' : 's'} (${css.length} characters)` })
  }) as Promise<void>
}

export function copySvg(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    await prepareSvgText(selected())
    const svg = layersSvg(selected(), doc.snapshot.width, doc.snapshot.height)
    if (!svg) {
      notify('refusal', 'Copy SVG works on shape, custom shape and type layers; none is selected.')
      return
    }
    await navigator.clipboard.writeText(svg)
    store.set({ status: `Copied SVG (${svg.length} characters)` })
  }) as Promise<void>
}
