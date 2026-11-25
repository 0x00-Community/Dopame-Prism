import { parseFont } from '../../tools/text.ts'
import { store } from '../store.ts'
import type { LayerNode, Rgb3, ShapeSpecWire, Subpath } from '../types.ts'
import { guarded } from './internal.ts'

function hex(c: Rgb3): string {
  return `#${c.map((v) => Math.round(v).toString(16).padStart(2, '0')).join('')}`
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

export function layerCss(n: LayerNode): string {
  const b = n.content_bounds ?? n.bounds
  const lines = [`.${slug(n.name)} {`, '  position: absolute;', `  left: ${b.x}px;`, `  top: ${b.y}px;`, `  width: ${b.w}px;`, `  height: ${b.h}px;`]
  if (n.opacity < 1) lines.push(`  opacity: ${+n.opacity.toFixed(2)};`)
  const s = n.shape
  if (s) {
    if (s.fill) lines.push(`  background-color: ${hex(s.fill)};`)
    if (s.kind === 'ellipse') lines.push('  border-radius: 50%;')
    else if (s.kind === 'rounded_rect' && s.radius) lines.push(`  border-radius: ${Math.round(s.radius)}px;`)
    if (s.stroke) lines.push(`  border: ${s.stroke.width}px ${s.stroke.dash?.length ? 'dashed' : 'solid'} ${hex(s.stroke.color)};`)
  }
  const t = n.text
  if (t) {
    const f = parseFont(t.font)
    lines.push(`  font-family: "${f.family}";`, `  font-size: ${t.size}px;`, `  line-height: ${t.leading}px;`, `  color: ${hex(t.color)};`)
    if (/bold/i.test(f.style)) lines.push('  font-weight: bold;')
    if (/italic/i.test(f.style)) lines.push('  font-style: italic;')
    if (t.align !== 'left') lines.push(`  text-align: ${t.align};`)
    if (t.tracking) lines.push(`  letter-spacing: ${+(t.tracking / 1000).toFixed(3)}em;`)
  }
  const sh = shadow(n)
  if (sh) lines.push(`  ${t ? 'text-shadow' : 'box-shadow'}: ${sh};`)
  const st = n.style?.stroke
  if (st?.enabled && !s) lines.push(`  outline: ${Math.round(st.size)}px solid ${rgba(st.color, st.opacity)};`)
  lines.push('}')
  return lines.join('\n')
}

function svgShape(s: ShapeSpecWire, opacity: number): string {
  const paint = `fill="${s.fill ? hex(s.fill) : 'none'}"${s.stroke ? ` stroke="${hex(s.stroke.color)}" stroke-width="${s.stroke.width}"` : ''}${opacity < 1 ? ` opacity="${+opacity.toFixed(2)}"` : ''}`
  const rot = s.angle ? ` transform="rotate(${+s.angle.toFixed(2)} ${s.x + s.w / 2} ${s.y + s.h / 2})"` : ''
  if (s.kind === 'ellipse') return `<ellipse cx="${s.x + s.w / 2}" cy="${s.y + s.h / 2}" rx="${s.w / 2}" ry="${s.h / 2}" ${paint}${rot}/>`
  if (s.kind === 'line') return `<line x1="${s.x}" y1="${s.y}" x2="${s.x + s.w}" y2="${s.y + s.h}" stroke="${hex(s.fill ?? s.stroke?.color ?? [0, 0, 0])}" stroke-width="${s.weight ?? 1}"${rot}/>`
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

function svgPath(n: LayerNode): string | null {
  const vm = n.vector_mask
  if (!vm || n.fill_layer?.kind !== 'solid') return null
  const d = subpathsD(vm.subpaths)
  if (!d) return null
  const rule = vm.subpaths.some((s) => s.op && s.op !== 'add') ? ' fill-rule="evenodd"' : ''
  return `<path d="${d}" fill="${hex(n.fill_layer.color)}"${rule}${n.opacity < 1 ? ` opacity="${+n.opacity.toFixed(2)}"` : ''}/>`
}

export function layersSvg(nodes: readonly LayerNode[], width: number, height: number): string | null {
  const items = nodes.map((n) => ({ n, el: n.shape ? svgShape(n.shape, n.opacity) : svgPath(n) })).filter((x) => x.el)
  if (items.length === 0) return null
  const body = items.map(({ n, el }) => `  <g id="${slug(n.name)}">${el}</g>`).join('\n')
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${width}" height="${height}" viewBox="0 0 ${width} ${height}">\n${body}\n</svg>`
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
    const svg = layersSvg(selected(), doc.snapshot.width, doc.snapshot.height)
    if (!svg) {
      store.set({ status: 'Copy SVG works on shape and custom shape layers; none is selected.' })
      return
    }
    await navigator.clipboard.writeText(svg)
    store.set({ status: `Copied SVG (${svg.length} characters)` })
  }) as Promise<void>
}
