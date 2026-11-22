import { adjustmentOf } from './adjustments.ts'
import type { LayerDisplayMeta } from './display.ts'
import { BLEND_INDEX, type Adjustment, type LayerNode } from './types.ts'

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
  const out: LayerDisplayMeta[] = []
  nodes.forEach((n, i) => {
    for (const g of (begins.get(i) ?? []).sort((a, b) => b - a)) {
      const group = nodes[g]!
      if (shown(g)) out.push({ id: `${group.id}#begin`, visible: true, opacity: group.opacity, mode: 0, mask: 0, maskValue: 255, op: 'begin', isolated: group.blend_mode !== 'pass-through' })
    }
    if (!shown(i)) return
    if (isGroup(n)) {
      out.push({ id: `${n.id}#end`, visible: true, opacity: n.opacity, mode: mode(n), mask: 0, maskValue: 255, op: 'end', isolated: n.blend_mode !== 'pass-through' })
      return
    }
    const adjust = isAdjustment(n) ? (adjusting?.get(n.id) ?? adjustmentOf(n)) : null
    out.push({
      id: n.id,
      visible: n.visible,
      opacity: n.opacity,
      mode: mode(n),
      mask: n.mask ? (n.mask.enabled ? 1 : 2) : 0,
      maskValue: n.mask?.default ?? 255,
      ...(adjust ? { op: 'adjust' as const, adjust } : {}),
    })
  })
  return out
}
