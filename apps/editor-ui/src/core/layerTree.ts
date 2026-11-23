import { adjustmentOf } from './adjustments.ts'
import type { LayerDisplayMeta } from './display.ts'
import { BLEND_INDEX, type Adjustment, type LayerLocks, type LayerNode, type LayerStyleSpec, type LockName, type Rect } from './types.ts'

// The snapshot lists layers bottom to top. A group header sits directly above its
// contiguous subtree and every node names its parent, so the tree is implicit in
// the flat order. These helpers derive the panel rows, drag targets and the GPU
// composite program from that list without the session or the panel duplicating
// tree walks.

export const isGroup = (n: LayerNode): boolean => n.kind === 'group'
export const isAdjustment = (n: LayerNode): boolean => n.kind === 'adjustment'
// Raster and type layers; groups and adjustment layers have no pixels.
export const ownsPixels = (n: LayerNode): boolean => !isGroup(n) && !isAdjustment(n)

function lookup(nodes: readonly LayerNode[]): Map<string, number> {
  return new Map(nodes.map((n, i) => [n.id, i]))
}

export function isInside(nodes: readonly LayerNode[], id: string, ancestor: string): boolean {
  const index = lookup(nodes)
  let p = nodes[index.get(id) ?? -1]?.parent_id ?? null
  for (let guard = 0; p && guard <= nodes.length; guard++) {
    if (p === ancestor) return true
    p = nodes[index.get(p) ?? -1]?.parent_id ?? null
  }
  return false
}

// The pixel layers a move of `id` carries along: the layer itself, or every
// non-group layer inside a group.
export function pixelSubtree(nodes: readonly LayerNode[], id: string): string[] {
  const node = nodes.find((n) => n.id === id)
  if (!node) return []
  if (!isGroup(node)) return [id]
  return nodes.filter((n) => !isGroup(n) && isInside(nodes, n.id, id)).map((n) => n.id)
}

// The display pseudo-layer that shows the Quick Mask channel (protocol §5.15).
export const QUICK_MASK_LAYER = '::quickmask'

export const NO_LOCKS: LayerLocks = { transparent: false, pixels: false, position: false, all: false }

// A layer's locks as the worker applies them (protocol §5.14): its own or any
// containing group's, with `all` implying the other three.
export function effectiveLocks(nodes: readonly LayerNode[], id: string): LayerLocks {
  const index = lookup(nodes)
  const out = { ...NO_LOCKS }
  let node = nodes[index.get(id) ?? -1]
  for (let guard = 0; node && guard <= nodes.length; guard++) {
    const l = node.locks ?? NO_LOCKS
    for (const k of Object.keys(out) as LockName[]) out[k] ||= l[k] || l.all
    node = node.parent_id ? nodes[index.get(node.parent_id) ?? -1] : undefined
  }
  return out
}

// Whether moving `id` is refused: its position is locked, or (for a group) that of
// any layer inside it.
export function positionLocked(nodes: readonly LayerNode[], id: string): boolean {
  if (effectiveLocks(nodes, id).position) return true
  return nodes.some((n) => isInside(nodes, n.id, id) && effectiveLocks(nodes, n.id).position)
}

// Layer styles (protocol §5.12): the worker derives a shadow and a stroke raster per
// styled layer; the display shows them as pseudo-layers `<id>::shadow` / `<id>::stroke`
// read with layer.read's `channel`. Color and Gradient Overlay are applied in the
// shader instead.
export type EffectChannel = 'shadow' | 'stroke' | 'glow' | 'inner' | 'inner_glow' | 'satin' | 'bevel_highlight' | 'bevel_shadow'
const EFFECT_CHANNELS: readonly string[] = ['shadow', 'stroke', 'glow', 'inner', 'inner_glow', 'satin', 'bevel_highlight', 'bevel_shadow']

export const effectId = (id: string, channel: EffectChannel): string => `${id}::${channel}`

export function parseEffectId(id: string): { layer: string; channel: EffectChannel } | null {
  const at = id.indexOf('::')
  if (at < 0) return null
  const channel = id.slice(at + 2)
  return EFFECT_CHANNELS.includes(channel) ? { layer: id.slice(0, at), channel: channel as EffectChannel } : null
}

// Gradient Overlay for the shader (protocol §5.12, the worker's gradient_position):
// linear t = dot(p, line.xy) + line.z; radial t = |p - line.xy| * line.z.
export function gradientMeta(g: LayerStyleSpec['gradient_overlay'], b: Rect): NonNullable<LayerDisplayMeta['gradient']> {
  const cx = b.x + b.w / 2
  const cy = b.y + b.h / 2
  const scale = Math.max(g.scale, 1) / 100
  let line: [number, number, number]
  if (g.style === 'radial') {
    const radius = (Math.max(b.w, b.h) / 2) * scale
    line = [cx, cy, radius > 0 ? 1 / radius : 0]
  } else {
    const a = (g.angle * Math.PI) / 180
    const dx = Math.cos(a)
    const dy = -Math.sin(a)
    const half = ((Math.abs(b.w * dx) + Math.abs(b.h * dy)) / 2) * scale
    line = half > 0 ? [dx / (2 * half), dy / (2 * half), 0.5 - (cx * dx + cy * dy) / (2 * half)] : [0, 0, 0.5]
  }
  return { from: g.from, to: g.to, opacity: g.opacity, mode: BLEND_INDEX[g.mode] ?? 0, radial: g.style === 'radial', reverse: g.reverse, line }
}

export function activeStyle(n: LayerNode): LayerStyleSpec | null {
  if (!ownsPixels(n) || !n.style) return null
  const s = n.style
  return s.drop_shadow.enabled || s.stroke.enabled || s.color_overlay.enabled || s.outer_glow?.enabled || s.inner_shadow?.enabled || s.inner_glow?.enabled || s.gradient_overlay?.enabled || s.bevel_emboss?.enabled || s.satin?.enabled ? s : null
}

// The effect pseudo-layers of a document with where their pixels can be: the layer's
// bounds grown by how far the effect reaches.
export function effectLayers(nodes: readonly LayerNode[], width: number, height: number): Array<{ id: string; bounds: Rect | null }> {
  const out: Array<{ id: string; bounds: Rect | null }> = []
  const grow = (b: Rect, m: number): Rect | null => {
    if (b.w <= 0 || b.h <= 0) return null
    const x = Math.max(0, b.x - m)
    const y = Math.max(0, b.y - m)
    return { x, y, w: Math.min(width, b.x + b.w + m) - x, h: Math.min(height, b.y + b.h + m) - y }
  }
  for (const n of nodes) {
    const s = activeStyle(n)
    if (!s) continue
    if (s.drop_shadow.enabled) out.push({ id: effectId(n.id, 'shadow'), bounds: grow(n.bounds, s.drop_shadow.size + s.drop_shadow.distance + 2) })
    if (s.outer_glow?.enabled) out.push({ id: effectId(n.id, 'glow'), bounds: grow(n.bounds, s.outer_glow.size + 2) })
    if (s.inner_shadow?.enabled) out.push({ id: effectId(n.id, 'inner'), bounds: grow(n.bounds, 0) })
    if (s.inner_glow?.enabled) out.push({ id: effectId(n.id, 'inner_glow'), bounds: grow(n.bounds, 0) })
    if (s.satin?.enabled) out.push({ id: effectId(n.id, 'satin'), bounds: grow(n.bounds, 0) })
    if (s.bevel_emboss?.enabled) {
      const reach = s.bevel_emboss.style === 'inner_bevel' ? 0 : s.bevel_emboss.size + s.bevel_emboss.soften + 4
      out.push({ id: effectId(n.id, 'bevel_shadow'), bounds: grow(n.bounds, reach) })
      out.push({ id: effectId(n.id, 'bevel_highlight'), bounds: grow(n.bounds, reach) })
    }
    if (s.stroke.enabled) out.push({ id: effectId(n.id, 'stroke'), bounds: grow(n.bounds, s.stroke.size + 2) })
  }
  return out
}

export interface TreeRow {
  readonly node: LayerNode
  readonly depth: number
  readonly children: number
}

// Panel rows, top first, skipping the contents of collapsed groups.
export function treeRows(nodes: readonly LayerNode[], collapsed: ReadonlySet<string>): TreeRow[] {
  const index = lookup(nodes)
  const depth = (n: LayerNode): number => {
    let d = 0
    for (let p = n.parent_id; p && d <= nodes.length; d++) p = nodes[index.get(p) ?? -1]?.parent_id ?? null
    return d
  }
  const hidden = (n: LayerNode): boolean => {
    for (let p = n.parent_id, guard = 0; p && guard <= nodes.length; guard++) {
      if (collapsed.has(p)) return true
      p = nodes[index.get(p) ?? -1]?.parent_id ?? null
    }
    return false
  }
  const children = new Map<string, number>()
  for (const n of nodes) if (n.parent_id) children.set(n.parent_id, (children.get(n.parent_id) ?? 0) + 1)
  const rows: TreeRow[] = []
  for (let i = nodes.length - 1; i >= 0; i--) {
    const n = nodes[i]!
    if (!hidden(n)) rows.push({ node: n, depth: depth(n), children: children.get(n.id) ?? 0 })
  }
  return rows
}

export type DropZone = 'above' | 'into' | 'below'

export interface DropPlan {
  readonly parent: string | null
  readonly index: number
}

// Where a dragged layer lands when released on `target` in `zone`, as layer.move
// arguments: `index` counts the new parent's children bottom to top after the
// dragged subtree has been taken out. Returns null for a drop that changes nothing
// or would put a group inside itself.
export function planDrop(nodes: readonly LayerNode[], dragId: string, target: TreeRow, zone: DropZone, collapsed: ReadonlySet<string>): DropPlan | null {
  const t = target.node
  if (t.id === dragId || isInside(nodes, t.id, dragId)) return null
  const childrenOf = (parent: string | null) => nodes.filter((n) => n.parent_id === parent && n.id !== dragId).map((n) => n.id)
  const intoTop = isGroup(t) && (zone === 'into' || (zone === 'below' && target.children > 0 && !collapsed.has(t.id)))
  const plan: DropPlan = intoTop
    ? { parent: t.id, index: childrenOf(t.id).length }
    : (() => {
        const siblings = childrenOf(t.parent_id)
        const at = siblings.indexOf(t.id)
        return { parent: t.parent_id, index: zone === 'above' ? at + 1 : at }
      })()
  const drag = nodes.find((n) => n.id === dragId)
  if (!drag) return null
  const was = nodes.filter((n) => n.parent_id === drag.parent_id).findIndex((n) => n.id === dragId)
  return plan.parent === drag.parent_id && plan.index === was ? null : plan
}

// The display program: layers bottom to top with begin/end markers around each
// visible group. Mirrors composite_program in the worker (layer_tree.cpp) so the
// GPU and CPU displays composite groups exactly like composite.read. `adjusting`
// overrides an adjustment layer's parameters while the Properties panel edits them.
export function displayProgram(nodes: readonly LayerNode[], adjusting?: ReadonlyMap<string, Adjustment>): LayerDisplayMeta[] {
  const index = lookup(nodes)
  const inside = (i: number, group: string): boolean => {
    let p = nodes[i]!.parent_id
    for (let guard = 0; p && guard <= nodes.length; guard++) {
      if (p === group) return true
      p = nodes[index.get(p) ?? -1]?.parent_id ?? null
    }
    return false
  }
  const shown = (i: number): boolean => {
    let n: LayerNode | undefined = nodes[i]
    for (let guard = 0; n && guard <= nodes.length; guard++) {
      if (!n.visible || n.opacity <= 0) return false
      n = n.parent_id ? nodes[index.get(n.parent_id) ?? -1] : undefined
    }
    return true
  }
  const mode = (n: LayerNode): number => (n.blend_mode === 'pass-through' ? 0 : (BLEND_INDEX[n.blend_mode] ?? 0))
  const begins = new Map<number, number[]>()
  nodes.forEach((n, i) => {
    if (!isGroup(n)) return
    let start = i
    while (start > 0 && inside(start - 1, n.id)) start--
    begins.set(start, [...(begins.get(start) ?? []), i])
  })
  // Clipping groups, as the worker's composite_program: an unclipped base and the
  // clipped siblings right above it composite as an isolated group with the base's mode
  // and opacity; the base draws at Normal, the clipped layers source-atop.
  const baseOf = new Map<number, number>()
  const runEnd = new Map<number, number>()
  const siblings = new Map<string | null, number[]>()
  nodes.forEach((n, i) => siblings.set(n.parent_id, [...(siblings.get(n.parent_id) ?? []), i]))
  for (const s of siblings.values()) {
    for (let p = 0; p < s.length; p++) {
      if (nodes[s[p]!]!.clipped) continue
      let q = p + 1
      while (q < s.length && nodes[s[q]!]!.clipped && !isGroup(nodes[s[q]!]!)) baseOf.set(s[q++]!, s[p]!)
      if (q > p + 1) runEnd.set(s[p]!, s[q - 1]!)
    }
  }
  const clipStarts = new Map<number, number>()
  const clipEnds = new Map<number, number>()
  for (const [b, last] of runEnd) {
    if (!shown(b)) continue
    let start = b
    if (isGroup(nodes[b]!)) while (start > 0 && inside(start - 1, nodes[b]!.id)) start--
    clipStarts.set(start, b)
    clipEnds.set(last, b)
  }
  const out: LayerDisplayMeta[] = []
  nodes.forEach((n, i) => {
    const clipBase = clipStarts.get(i)
    let clipBegun = false
    const beginClip = () => {
      if (clipBase === undefined || clipBegun) return
      clipBegun = true
      out.push({ id: `${nodes[clipBase]!.id}#clip`, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'begin', isolated: true })
    }
    const closeClip = () => {
      const b = clipEnds.get(i)
      if (b === undefined) return
      const base = nodes[b]!
      out.push({ id: `${base.id}#clipend`, visible: true, opacity: base.opacity, mode: mode(base), mask: 0, maskValue: 255, op: 'end', isolated: true })
    }
    for (const g of (begins.get(i) ?? []).sort((a, b) => b - a)) {
      if (clipBase !== undefined && g <= clipBase) beginClip()
      const group = nodes[g]!
      if (shown(g)) out.push({ id: `${group.id}#begin`, visible: true, opacity: group.opacity, mode: 0, mask: 0, maskValue: 255, op: 'begin', isolated: group.blend_mode !== 'pass-through' || runEnd.has(g) })
    }
    beginClip()
    const from = out.length
    const clippedTo = baseOf.get(i)
    if (!shown(i) || (clippedTo !== undefined && !shown(clippedTo))) {
      closeClip()
      return
    }
    const isBase = runEnd.has(i)
    if (isGroup(n)) {
      // The end carries the group's id so its mask pages (keyed by layer id) resolve.
      out.push({ id: n.id, visible: true, opacity: isBase ? 1 : n.opacity, mode: isBase ? 0 : mode(n), mask: n.mask ? (n.mask.enabled ? 1 : 2) : 0, maskValue: n.mask?.default ?? 255, op: 'end', isolated: n.blend_mode !== 'pass-through' || isBase })
      return
    }
    // A clipping base's opacity and mode go to its clipping group instead.
    const layerOpacity = isBase ? 1 : n.opacity
    const adjust = isAdjustment(n) ? (adjusting?.get(n.id) ?? adjustmentOf(n)) : null
    const style = activeStyle(n)
    const effect = (channel: EffectChannel, e: { opacity: number; mode: string }): LayerDisplayMeta => ({
      id: effectId(n.id, channel),
      visible: true,
      opacity: layerOpacity * e.opacity,
      mode: BLEND_INDEX[e.mode as keyof typeof BLEND_INDEX] ?? 0,
      mask: 0,
      maskValue: 255,
    })
    if (style?.drop_shadow.enabled) out.push(effect('shadow', style.drop_shadow))
    if (style?.outer_glow?.enabled) out.push(effect('glow', style.outer_glow))
    const overlay = style?.color_overlay.enabled ? style.color_overlay : null
    const gradient = style?.gradient_overlay?.enabled ? gradientMeta(style.gradient_overlay, n.bounds) : null
    out.push({
      id: n.id,
      visible: n.visible,
      opacity: layerOpacity * (n.fill ?? 1),
      mode: isBase ? 0 : mode(n),
      mask: n.mask ? (n.mask.enabled ? 1 : 2) : 0,
      maskValue: n.mask?.default ?? 255,
      ...(adjust ? { op: 'adjust' as const, adjust } : {}),
      ...(overlay ? { overlay: { color: overlay.color, opacity: overlay.opacity, mode: BLEND_INDEX[overlay.mode] ?? 0 } } : {}),
      ...(gradient ? { gradient } : {}),
    })
    // Photoshop's order over the layer: Satin, Inner Glow, Inner Shadow, Bevel, Stroke.
    if (style?.satin?.enabled) out.push(effect('satin', style.satin))
    if (style?.inner_glow?.enabled) out.push(effect('inner_glow', style.inner_glow))
    if (style?.inner_shadow?.enabled) out.push(effect('inner', style.inner_shadow))
    if (style?.bevel_emboss?.enabled) {
      const b = style.bevel_emboss
      out.push(effect('bevel_shadow', { opacity: b.shadow_opacity, mode: b.shadow_mode }))
      out.push(effect('bevel_highlight', { opacity: b.highlight_opacity, mode: b.highlight_mode }))
    }
    if (style?.stroke.enabled) out.push(effect('stroke', style.stroke))
    if (clippedTo !== undefined) for (let k = from; k < out.length; k++) out[k] = { ...out[k]!, atop: true }
    closeClip()
  })
  return out
}
