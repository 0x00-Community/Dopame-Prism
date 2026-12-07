import { adjustmentOf } from './adjustments.ts'
import { artboardFill } from './artboard.ts'
import { packBlendIf } from './blendIf.ts'
import { hasEffects, styleInstances, type MultiKind } from './styles.ts'
import type { LayerDisplayMeta } from './display.ts'
import { gradientTable, twoStop } from './gradient.ts'
import { BLEND_INDEX, FILL_SPECIAL, type Adjustment, type GradientStops, type GradientStyleName, type LayerLocks, type LayerNode, type LayerStyleSpec, type LockName, type Rect } from './types.ts'

export const isGroup = (n: LayerNode): boolean => n.kind === 'group'
export const isAdjustment = (n: LayerNode): boolean => n.kind === 'adjustment'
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

export const contentBounds = (n: LayerNode): Rect => n.content_bounds ?? n.bounds

export function pixelSubtree(nodes: readonly LayerNode[], id: string): string[] {
  const node = nodes.find((n) => n.id === id)
  if (!node) return []
  if (!isGroup(node)) return [id]
  return nodes.filter((n) => !isGroup(n) && isInside(nodes, n.id, id)).map((n) => n.id)
}

export const QUICK_MASK_LAYER = '::quickmask'

export const NO_LOCKS: LayerLocks = { transparent: false, pixels: false, position: false, all: false }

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

export function positionLocked(nodes: readonly LayerNode[], id: string): boolean {
  if (effectiveLocks(nodes, id).position) return true
  return nodes.some((n) => isInside(nodes, n.id, id) && effectiveLocks(nodes, n.id).position)
}

type BaseChannel = 'shadow' | 'stroke' | 'glow' | 'inner' | 'inner_glow' | 'satin' | 'pattern_overlay' | 'bevel_highlight' | 'bevel_shadow' | 'color_overlay' | 'gradient_overlay'
export type EffectChannel = BaseChannel | `${BaseChannel}~${number}`
const maskFlag = (n: LayerNode): 0 | 1 | 2 | 3 => {
  if (!n.display_mask) return 0
  if (!n.display_mask.enabled) return 2
  const pixel = n.mask?.enabled ? n.mask.linked !== false : null
  const vector = n.vector_mask?.enabled ? n.vector_mask.linked !== false : null
  return pixel !== true && vector !== true ? 3 : 1
}

const EFFECT_CHANNELS: readonly string[] = ['shadow', 'stroke', 'glow', 'inner', 'inner_glow', 'satin', 'pattern_overlay', 'bevel_highlight', 'bevel_shadow']
const INSTANCE_ONLY: readonly string[] = ['color_overlay', 'gradient_overlay']

const channelBase = (c: string): string => (/^[a-z_]+~\d{1,2}$/.test(c) ? c.slice(0, c.indexOf('~')) : c)

const MULTI_CHANNEL: Readonly<Record<MultiKind, BaseChannel>> = { drop_shadow: 'shadow', inner_shadow: 'inner', stroke: 'stroke', color_overlay: 'color_overlay', gradient_overlay: 'gradient_overlay' }

export const isEffectChannel = (c: string | undefined): c is EffectChannel =>
  c !== undefined && (EFFECT_CHANNELS.includes(channelBase(c)) || (c !== channelBase(c) && INSTANCE_ONLY.includes(channelBase(c))))

export const effectId = (id: string, channel: EffectChannel): string => `${id}::${channel}`

export function parseEffectId(id: string): { layer: string; channel: EffectChannel } | null {
  const at = id.indexOf('::')
  if (at < 0) return null
  const channel = id.slice(at + 2)
  return isEffectChannel(channel) ? { layer: id.slice(0, at), channel } : null
}

export const GRADIENT_STYLES: readonly GradientStyleName[] = ['linear', 'radial', 'angle', 'reflected', 'diamond']

export function gradientMeta(g: LayerStyleSpec['gradient_overlay'], b: Rect): NonNullable<LayerDisplayMeta['gradient']> {
  const cx = b.x + b.w / 2
  const cy = b.y + b.h / 2
  const scale = Math.max(g.scale, 1) / 100
  const a = (g.angle * Math.PI) / 180
  const dx = Math.cos(a)
  const dy = -Math.sin(a)
  const half = ((Math.abs(b.w * dx) + Math.abs(b.h * dy)) / 2) * scale
  const radius = (Math.max(b.w, b.h) / 2) * scale
  const style = GRADIENT_STYLES.indexOf(g.style)
  let line: [number, number, number]
  if (style <= 0) line = half > 0 ? [dx / (2 * half), dy / (2 * half), 0.5 - (cx * dx + cy * dy) / (2 * half)] : [0, 0, 0.5]
  else if (g.style === 'reflected') line = [cx, cy, half > 0 ? 1 / half : 0]
  else line = [cx, cy, radius > 0 ? 1 / radius : 0]
  return {
    from: g.from,
    to: g.to,
    opacity: g.opacity,
    fromAlpha: g.from_opacity ?? 1,
    toAlpha: g.to_opacity ?? 1,
    mode: BLEND_INDEX[g.mode] ?? 0,
    style: Math.max(style, 0),
    reverse: g.reverse,
    line,
    dir: [dx, dy],
    ...(g.stops || (g.interpolation && g.interpolation !== 'classic') ? { table: stopsTable(g) } : {}),
  }
}

const TABLES = new Map<string, readonly number[]>()

export function stopsTable(g: GradientStops): readonly number[] {
  const method = g.interpolation ?? 'classic'
  const key = JSON.stringify([g.stops, g.opacity_stops, g.stops ? null : [g.from, g.to, g.from_opacity, g.to_opacity], method])
  const hit = TABLES.get(key)
  if (hit) return hit
  const resolved = g.stops
    ? { colors: g.stops, opacities: g.opacity_stops ?? [] }
    : twoStop([g.from[0], g.from[1], g.from[2], (g.from_opacity ?? 1) * 255], [g.to[0], g.to[1], g.to[2], (g.to_opacity ?? 1) * 255])
  const out = gradientTable(resolved, method)
  if (TABLES.size > 64) TABLES.clear()
  TABLES.set(key, out)
  return out
}

export function activeStyle(n: LayerNode): LayerStyleSpec | null {
  if (!ownsPixels(n) || !n.style) return null
  return hasEffects(n.style) ? n.style : null
}

export function carriedIds(nodes: readonly LayerNode[], ids: readonly string[]): string[] {
  const pixels = new Set(ids.flatMap((id) => pixelSubtree(nodes, id)))
  const effects = effectLayers(nodes, 0, 0).map((e) => e.id)
  return [...pixels, ...effects.filter((e) => pixels.has(parseEffectId(e)?.layer ?? ''))]
}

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
    if (s.pattern_overlay?.enabled) out.push({ id: effectId(n.id, 'pattern_overlay'), bounds: grow(n.bounds, 0) })
    if (s.bevel_emboss?.enabled) {
      const reach = s.bevel_emboss.style === 'inner_bevel' ? 0 : s.bevel_emboss.size + s.bevel_emboss.soften + 4
      out.push({ id: effectId(n.id, 'bevel_shadow'), bounds: grow(n.bounds, reach) })
      out.push({ id: effectId(n.id, 'bevel_highlight'), bounds: grow(n.bounds, reach) })
    }
    if (s.stroke.enabled) out.push({ id: effectId(n.id, 'stroke'), bounds: grow(n.bounds, s.stroke.size + 2) })
    for (const i of styleInstances(s)) {
      if (!i.effect.enabled) continue
      const e = i.effect as { size?: number; distance?: number }
      const reach = i.kind === 'drop_shadow' ? (e.size ?? 0) + (e.distance ?? 0) + 2 : i.kind === 'stroke' ? (e.size ?? 0) + 2 : 0
      out.push({ id: effectId(n.id, `${MULTI_CHANNEL[i.kind]}~${i.channel}`), bounds: grow(n.bounds, reach) })
    }
  }
  return out
}

export interface TreeRow {
  readonly node: LayerNode
  readonly depth: number
  readonly children: number
}

const FILTER_KINDS: Readonly<Record<string, string>> = { raster: 'pixel', adjustment: 'adjustment', fill: 'adjustment', text: 'type', shape: 'shape', smart: 'smart' }

export function filterActive(f: { readonly mode: string; readonly kinds: readonly string[]; readonly name: string; readonly on: boolean; readonly color?: string }): boolean {
  if (!f.on) return false
  return f.mode === 'selected' || f.mode === 'color' || (f.mode === 'kind' && f.kinds.length > 0) || (f.mode === 'name' && f.name.trim() !== '')
}

export function filterRows(
  nodes: readonly LayerNode[],
  f: { readonly mode: string; readonly kinds: readonly string[]; readonly name: string; readonly color?: string },
  selected: ReadonlySet<string>,
): TreeRow[] {
  const needle = f.name.trim().toLowerCase()
  const rows: TreeRow[] = []
  for (let i = nodes.length - 1; i >= 0; i--) {
    const n = nodes[i]!
    const match =
      f.mode === 'selected'
        ? selected.has(n.id)
        : f.mode === 'color'
          ? (n.color_label ?? 'none') === (f.color ?? 'red')
        : f.mode === 'name'
          ? n.name.toLowerCase().includes(needle)
          : !isGroup(n) && f.kinds.includes(FILTER_KINDS[n.kind] ?? '')
    if (match) rows.push({ node: n, depth: 0, children: 0 })
  }
  return rows
}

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

export function nextActive(before: readonly LayerNode[], present: ReadonlySet<string>, id: string): string | null {
  const at = before.findIndex((n) => n.id === id)
  if (at < 0) return null
  for (let i = at - 1; i >= 0; i--) if (present.has(before[i]!.id)) return before[i]!.id
  for (let i = at + 1; i < before.length; i++) if (present.has(before[i]!.id)) return before[i]!.id
  return null
}

export interface InsertSlot {
  readonly index: number
  readonly parent?: string
}

export function insertSlot(nodes: readonly LayerNode[], activeId: string): InsertSlot {
  const at = nodes.findIndex((n) => n.id === activeId)
  const active = nodes[at]
  if (!active) return { index: nodes.length }
  if (isGroup(active)) return { index: at, parent: active.id }
  return { index: at + 1 }
}

export function arrangeStep(nodes: readonly LayerNode[], id: string, dir: 'forward' | 'backward', floor = 0): DropPlan | null {
  const layer = nodes.find((n) => n.id === id)
  if (!layer) return null
  const siblings = nodes.filter((n) => n.parent_id === layer.parent_id)
  const i = siblings.findIndex((n) => n.id === id)
  const low = layer.parent_id === null ? floor : 0
  const canEnter = !layer.artboard
  const childCount = (g: string) => nodes.filter((n) => n.parent_id === g).length
  const leave = (above: boolean): DropPlan | null => {
    const parent = nodes.find((n) => n.id === layer.parent_id)
    if (!parent) return null
    const outer = nodes.filter((n) => n.parent_id === parent.parent_id)
    const p = outer.findIndex((n) => n.id === parent.id)
    return { parent: parent.parent_id, index: above ? p + 1 : p }
  }
  if (dir === 'forward') {
    const next = siblings[i + 1]
    if (!next) return leave(true)
    return canEnter && isGroup(next) ? { parent: next.id, index: 0 } : { parent: layer.parent_id, index: i + 1 }
  }
  if (i <= low) return i === 0 ? leave(false) : null
  const prev = siblings[i - 1]!
  return canEnter && isGroup(prev) ? { parent: prev.id, index: childCount(prev.id) } : { parent: layer.parent_id, index: i - 1 }
}

export function effectivelyVisible(nodes: readonly LayerNode[], id: string): boolean {
  const index = lookup(nodes)
  let n = nodes[index.get(id) ?? -1]
  for (let guard = 0; n && guard <= nodes.length; guard++) {
    if (!n.visible) return false
    if (!n.parent_id) return true
    n = nodes[index.get(n.parent_id) ?? -1]
  }
  return true
}

export function typeLayerAt(nodes: readonly LayerNode[], x: number, y: number, boundsOf: (n: LayerNode) => Rect | null): LayerNode | null {
  for (let i = nodes.length - 1; i >= 0; i--) {
    const n = nodes[i]!
    if (n.kind !== 'text' || !n.text || !effectivelyVisible(nodes, n.id)) continue
    const b = boundsOf(n)
    if (b && x >= b.x && x <= b.x + b.w && y >= b.y && y <= b.y + b.h) return n
  }
  return null
}

/** Mark slots the GPU compositor keeps per pixel (WGSL `marks`); the Worker uses the same limit. */
export const KNOCKOUT_MARKS = 4

function fillOf(n: LayerNode, layerOpacity: number, isBase: boolean): { opacity: number; fill?: number } {
  const fill = n.fill ?? 1
  if (isBase || fill >= 1 || n.blend_mode === 'pass-through' || !FILL_SPECIAL.has(n.blend_mode)) return { opacity: layerOpacity * fill }
  return { opacity: layerOpacity, fill }
}

function boardOf(n: LayerNode): { board?: NonNullable<LayerDisplayMeta['board']> } {
  const a = n.artboard
  return a ? { board: { rect: a.rect, fill: artboardFill(a.background, a.color) } } : {}
}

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
  const baseOf = new Map<number, number>()
  const runEnd = new Map<number, number>()
  const siblings = new Map<string | null, number[]>()
  nodes.forEach((n, i) => siblings.set(n.parent_id, [...(siblings.get(n.parent_id) ?? []), i]))
  for (const s of siblings.values()) {
    for (let p = 0; p < s.length; p++) {
      if (nodes[s[p]!]!.clipped) continue
      let q = p + 1
      while (q < s.length && nodes[s[q]!]!.clipped) baseOf.set(s[q++]!, s[p]!)
      if (q > p + 1) runEnd.set(s[p]!, s[q - 1]!)
    }
  }
  const drawn = (i: number): boolean => {
    if (!shown(i)) return false
    let at: number | undefined = i
    for (let guard = 0; at !== undefined && at >= 0 && guard <= nodes.length; guard++) {
      const base = baseOf.get(at)
      if (base !== undefined && !shown(base)) return false
      const parent: string | null = nodes[at]!.parent_id
      at = parent ? index.get(parent) : undefined
    }
    return true
  }
  const passBase = (g: number): boolean => {
    const n = nodes[g]!
    return isGroup(n) && n.blend_mode === 'pass-through' && !n.artboard && runEnd.has(g)
  }
  const childrenFrom = new Map<number, number>()
  const clipStarts = new Map<number, number>()
  const clipEnds = new Map<number, number>()
  for (const [b, last] of runEnd) {
    if (!drawn(b)) continue
    let start = b
    if (isGroup(nodes[b]!)) while (start > 0 && inside(start - 1, nodes[b]!.id)) start--
    clipStarts.set(start, b)
    clipEnds.set(last, b)
  }
  // Knockout, the same rule as the Worker's layer_program (native.md §6.117): a knockout layer or group is drawn
  // isolated and its end knocks out to its parent's start (shallow) or the nearest isolated ancestor's start (deep);
  // at the top level both knock out to the Background, or to transparency. Targets that are not transparent are
  // 'mark' entries; past KNOCKOUT_MARKS slots the target becomes transparent.
  const first = nodes[0]
  const background = first && first.background && !first.parent_id && !isGroup(first) && !isAdjustment(first) && drawn(0) ? 0 : -1
  const knocks = nodes.map((n, i) => !!n.knockout && n.knockout !== 'none' && !isAdjustment(n) && !n.artboard && !baseOf.has(i) && !runEnd.has(i) && drawn(i))
  const isolatedBegin = (g: number) => nodes[g]!.blend_mode !== 'pass-through' || runEnd.has(g) || baseOf.has(g) || knocks[g]!
  const boardFilled = (g: number) => {
    const a = nodes[g]!.artboard
    return !!a && artboardFill(a.background, a.color)[3] !== 0
  }
  const target = new Map<number, number>()
  const markSlot = new Map<number, number>()
  // Anything inside a pass-through clipping base keeps no knockout, however deep (before any target is chosen).
  nodes.forEach((n, i) => {
    for (let p = n.parent_id ? index.get(n.parent_id) : undefined, guard = 0; knocks[i] && p !== undefined && guard <= nodes.length; guard++) {
      knocks[i] = !passBase(p)
      const up: string | null = nodes[p]!.parent_id
      p = up ? index.get(up) : undefined
    }
  })
  nodes.forEach((n, i) => {
    if (!knocks[i]) return
    let at = -1
    let top = true
    for (let p = n.parent_id ? index.get(n.parent_id) : undefined, guard = 0; p !== undefined && guard <= nodes.length; guard++) {
      if (isolatedBegin(p) || n.knockout === 'shallow') {
        at = isolatedBegin(p) && !boardFilled(p) ? -1 : p
        top = false
        break
      }
      const up: string | null = nodes[p]!.parent_id
      p = up ? index.get(up) : undefined
    }
    if (top) at = background
    target.set(i, at)
    if (at >= 0 && !markSlot.has(at)) markSlot.set(at, markSlot.size)
  })
  const markAfter = (at: number) => {
    const slot = markSlot.get(at)
    if (slot !== undefined && slot < KNOCKOUT_MARKS) out.push({ id: `${nodes[at]!.id}#mark`, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'mark', mark: slot })
  }
  const knockEnd = (i: number) => {
    const n = nodes[i]!
    const at = target.get(i) ?? -1
    const slot = at >= 0 ? (markSlot.get(at) ?? -1) : -1
    return { op: 'end' as const, isolated: true, knockout: true, mark: slot < KNOCKOUT_MARKS ? slot : -1, opacity: n.opacity, fill: n.fill ?? 1, mode: mode(n) }
  }
  const out: LayerDisplayMeta[] = []
  nodes.forEach((n, i) => {
    const clipBase = clipStarts.get(i)
    let clipBegun = false
    const beginClip = () => {
      if (clipBase === undefined || clipBegun) return
      clipBegun = true
      out.push({ id: `${nodes[clipBase]!.id}#clip`, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'begin', isolated: !isAdjustment(nodes[clipBase]!) && !passBase(clipBase) })
    }
    const closeClip = () => {
      const b = clipEnds.get(i)
      if (b === undefined) return
      const base = nodes[b]!
      const blendIf = packBlendIf(base.blend_if)
      if (isAdjustment(base)) {
        out.push({ id: base.id, visible: true, opacity: base.opacity, mode: mode(base), mask: maskFlag(base), maskValue: base.display_mask?.default ?? 255, op: 'end', keepAlpha: true, ...(blendIf ? { blendIf } : {}) })
        return
      }
      out.push({ id: `${base.id}#clipend`, visible: true, opacity: base.opacity, mode: mode(base), mask: 0, maskValue: 255, op: 'end', isolated: true, ...(blendIf ? { blendIf } : {}) })
    }
    for (const g of (begins.get(i) ?? []).sort((a, b) => b - a)) {
      if (clipBase !== undefined && g <= clipBase) beginClip()
      const group = nodes[g]!
      if (drawn(g) && passBase(g)) childrenFrom.set(g, out.length)
      else if (drawn(g)) {
        out.push({ id: `${group.id}#begin`, visible: true, opacity: group.opacity, mode: 0, mask: 0, maskValue: 255, op: 'begin', isolated: isolatedBegin(g), ...boardOf(group) })
        markAfter(g)
      }
    }
    beginClip()
    const from = out.length
    const clippedTo = baseOf.get(i)
    if (!drawn(i)) {
      closeClip()
      return
    }
    const isBase = runEnd.has(i)
    const blendIf = isBase ? undefined : packBlendIf(n.blend_if)
    const childrenAt = childrenFrom.get(i)
    if (childrenAt !== undefined) {
      const children = out.slice(childrenAt).map((m) => ({ ...m, shadow: true }))
      out.push({ id: `${n.id}#alpha`, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'begin', isolated: true }, ...children)
      out.push({ id: n.id, visible: true, opacity: n.fill ?? 1, mode: 0, mask: maskFlag(n), maskValue: n.display_mask?.default ?? 255, op: 'end', uncomposite: true })
      closeClip()
      return
    }
    if (isGroup(n)) {
      if (knocks[i]) out.push({ id: n.id, visible: true, mask: maskFlag(n), maskValue: n.display_mask?.default ?? 255, ...knockEnd(i) })
      else out.push({ id: n.id, visible: true, opacity: (isBase ? 1 : n.opacity) * (n.fill ?? 1), mode: isBase ? 0 : mode(n), mask: maskFlag(n), maskValue: n.display_mask?.default ?? 255, op: 'end', isolated: n.blend_mode !== 'pass-through' || isBase || clippedTo !== undefined, ...(clippedTo !== undefined ? { atop: true } : {}), ...(blendIf ? { blendIf } : {}), ...boardOf(n) })
      closeClip()
      return
    }
    const knock = knocks[i]!
    const layerOpacity = isBase ? 1 : n.opacity
    // A knockout layer and its overlays are drawn at full opacity, fill and Normal inside an isolated pair whose end
    // applies them (the Worker's `inner`).
    const inner = knock ? 1 : layerOpacity
    const adjust = isAdjustment(n) ? (adjusting?.get(n.id) ?? adjustmentOf(n)) : null
    const style = activeStyle(n)
    const effect = (channel: EffectChannel, e: { opacity: number; mode: string }, within = layerOpacity): LayerDisplayMeta => ({
      id: effectId(n.id, channel),
      visible: true,
      opacity: within * e.opacity,
      mode: BLEND_INDEX[e.mode as keyof typeof BLEND_INDEX] ?? 0,
      mask: 0,
      maskValue: 255,
    })
    const extras = style ? styleInstances(style).filter((i) => i.effect.enabled) : []
    const more = (kind: MultiKind) => {
      for (const i of extras) if (i.kind === kind) out.push(effect(`${MULTI_CHANNEL[kind]}~${i.channel}`, i.effect))
    }
    if (style?.drop_shadow.enabled) out.push(effect('shadow', style.drop_shadow))
    more('drop_shadow')
    if (style?.outer_glow?.enabled) out.push(effect('glow', style.outer_glow))
    const overlay = style?.color_overlay.enabled ? style.color_overlay : null
    const grad = style?.gradient_overlay?.enabled ? gradientMeta(style.gradient_overlay, n.bounds) : null
    const gradient = grad ? { ...grad, opacity: inner * grad.opacity } : null
    if (knock) out.push({ id: `${n.id}#knockout`, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, op: 'begin', isolated: true })
    out.push({
      id: n.id,
      visible: n.visible,
      ...(knock ? { opacity: 1 } : fillOf(n, layerOpacity, isBase)),
      ...(blendIf && !knock ? { blendIf } : {}),
      mode: isBase || knock ? 0 : mode(n),
      mask: isBase && adjust ? 0 : maskFlag(n),
      maskValue: isBase && adjust ? 255 : (n.display_mask?.default ?? 255),
      ...(adjust ? { op: 'adjust' as const, adjust } : {}),
      ...(overlay ? { overlay: { color: overlay.color, opacity: inner * overlay.opacity, mode: BLEND_INDEX[overlay.mode] ?? 0 } } : {}),
      ...(gradient ? { gradient } : {}),
    })
    if (style?.pattern_overlay?.enabled) out.push(effect('pattern_overlay', style.pattern_overlay, inner))
    if (!adjust) for (const i of extras) if (i.kind === 'color_overlay' || i.kind === 'gradient_overlay') out.push(effect(`${MULTI_CHANNEL[i.kind]}~${i.channel}`, i.effect, inner))
    if (knock) out.push({ id: `${n.id}#knockend`, visible: true, mask: 0, maskValue: 255, ...knockEnd(i) })
    if (style?.satin?.enabled) out.push(effect('satin', style.satin))
    if (style?.inner_glow?.enabled) out.push(effect('inner_glow', style.inner_glow))
    if (style?.inner_shadow?.enabled) out.push(effect('inner', style.inner_shadow))
    more('inner_shadow')
    if (style?.bevel_emboss?.enabled) {
      const b = style.bevel_emboss
      out.push(effect('bevel_shadow', { opacity: b.shadow_opacity, mode: b.shadow_mode }))
      out.push(effect('bevel_highlight', { opacity: b.highlight_opacity, mode: b.highlight_mode }))
    }
    if (style?.stroke.enabled) out.push(effect('stroke', style.stroke))
    more('stroke')
    if (clippedTo !== undefined) for (let k = from; k < out.length; k++) out[k] = { ...out[k]!, atop: true }
    if (i === background) markAfter(i)
    closeClip()
  })
  return out
}

export function programDepth(program: readonly Pick<LayerDisplayMeta, 'op'>[]): number {
  let depth = 0
  let max = 0
  for (const m of program) {
    if (m.op === 'begin') max = Math.max(max, ++depth)
    else if (m.op === 'end') depth = Math.max(0, depth - 1)
  }
  return max
}

export function toggleLayerSelection(selected: readonly string[], active: string, id: string): { ids: string[]; active: string } | null {
  if (!selected.includes(id)) return { ids: [...selected, id], active: id }
  if (selected.length <= 1) return null
  const ids = selected.filter((s) => s !== id)
  return { ids, active: id === active ? ids[ids.length - 1]! : active }
}
