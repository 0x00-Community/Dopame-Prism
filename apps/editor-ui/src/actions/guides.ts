import { guarded } from './internal.ts'
import { op } from '../model/ops.ts'
import { store } from '../state/store.ts'
import { extraShown } from '../state/extras.ts'
import type { DocumentSession } from '../session/session.ts'
import type { Guides } from '../model/types.ts'
import { contentBounds } from '../model/layerTree.ts'

export type { Guides } from '../model/types.ts'

const NONE: Guides = { h: [], v: [] }
const SNAP_PX = 8

export function guidesOf(doc: DocumentSession | null | undefined): Guides {
  return doc?.snapshot.guides ?? NONE
}

function setGuides(doc: DocumentSession, label: string, next: Guides): void {
  void guarded(() => doc.commit(label, [op('document.guides.set', '', { h: next.h, v: next.v })]))
}

export function addGuide(doc: DocumentSession, axis: 'h' | 'v', pos: number): void {
  const g = guidesOf(doc)
  setGuides(doc, 'New Guide', { ...g, [axis]: [...g[axis], pos] })
}

export function moveGuide(doc: DocumentSession, axis: 'h' | 'v', index: number, pos: number | null): void {
  const g = guidesOf(doc)
  const list = [...g[axis]]
  if (pos === null) list.splice(index, 1)
  else if (list[index] === pos) return
  else list[index] = pos
  setGuides(doc, pos === null ? 'Delete Guide' : 'Move Guide', { ...g, [axis]: list })
}

export function guidesFromShape(doc: DocumentSession): void {
  const node = doc.activeLayer
  const b = node ? (node.content_bounds ?? node.bounds) : null
  if (!b || b.w <= 0 || b.h <= 0) {
    store.set({ status: 'The active layer has no content to make guides from.' })
    return
  }
  const g = guidesOf(doc)
  const add = (list: readonly number[], values: readonly number[]) => [...list, ...values.filter((v) => !list.includes(v))]
  setGuides(doc, 'New Guides From Shape', { h: add(g.h, [b.y, b.y + b.h / 2, b.y + b.h]), v: add(g.v, [b.x, b.x + b.w / 2, b.x + b.w]) })
}

export function clearGuides(doc: DocumentSession): void {
  const g = guidesOf(doc)
  if (g.h.length || g.v.length) setGuides(doc, 'Clear Guides', NONE)
}

export function guideAt(doc: DocumentSession, x: number, y: number): { axis: 'h' | 'v'; index: number } | null {
  if (!extraShown(store.state, 'guides')) return null
  const g = guidesOf(doc)
  const reach = 4 / doc.view.zoom
  const v = g.v.findIndex((gx) => Math.abs(gx - x) <= reach)
  if (v >= 0) return { axis: 'v', index: v }
  const h = g.h.findIndex((gy) => Math.abs(gy - y) <= reach)
  if (h >= 0) return { axis: 'h', index: h }
  return null
}

function gridStep(): number | null {
  const s = store.state
  return extraShown(s, 'grid') && s.snapTo.grid ? s.gridSpacing / Math.max(1, s.gridSubdivisions) : null
}

function targets(doc: DocumentSession, axis: 'x' | 'y', value = 0, exclude: readonly string[] = []): number[] {
  const to = store.state.snapTo
  const g = guidesOf(doc)
  const edge = axis === 'x' ? doc.snapshot.width : doc.snapshot.height
  const step = gridStep()
  const grid = step ? [Math.floor(value / step) * step, Math.ceil(value / step) * step] : []
  const guides = to.guides && extraShown(store.state, 'guides') ? (axis === 'x' ? g.v : g.h) : []
  const bounds = to.bounds ? [0, edge / 2, edge] : []
  const layers = to.layers ? layerEdges(doc, axis, exclude) : []
  return [...guides, ...bounds, ...grid, ...layers]
}

function layerEdges(doc: DocumentSession, axis: 'x' | 'y', exclude: readonly string[]): number[] {
  const out: number[] = []
  for (const n of doc.layers) {
    if (!n.visible || n.kind === 'group' || n.kind === 'adjustment' || exclude.includes(n.id)) continue
    const b = contentBounds(n)
    if (b.w <= 0 || b.h <= 0) continue
    const [lo, size] = axis === 'x' ? [b.x, b.w] : [b.y, b.h]
    out.push(lo, lo + size / 2, lo + size)
  }
  return out
}

export function snapValue(doc: DocumentSession, axis: 'x' | 'y', value: number): number {
  if (!store.state.snap) return value
  const reach = SNAP_PX / doc.view.zoom
  let best = value
  let dist = reach
  for (const t of targets(doc, axis, value)) {
    const d = Math.abs(t - value)
    if (d <= dist) {
      dist = d
      best = t
    }
  }
  return best
}

export function snapShift(doc: DocumentSession, axis: 'x' | 'y', edges: readonly number[], exclude: readonly string[] = []): number {
  if (!store.state.snap) return 0
  const reach = SNAP_PX / doc.view.zoom
  let shift = 0
  let dist = reach
  for (const e of edges) {
    for (const t of targets(doc, axis, e, exclude)) {
      const d = Math.abs(t - e)
      if (d <= dist) {
        dist = d
        shift = t - e
      }
    }
  }
  return Math.round(shift)
}

export interface GuideLayoutSpec {
  readonly columns: { readonly on: boolean; readonly count: number; readonly width: number | null; readonly gutter: number }
  readonly rows: { readonly on: boolean; readonly count: number; readonly height: number | null; readonly gutter: number }
  readonly margin: { readonly on: boolean; readonly top: number; readonly left: number; readonly bottom: number; readonly right: number }
  readonly center: boolean
  readonly clear: boolean
}

export const DEFAULT_GUIDE_LAYOUT: GuideLayoutSpec = {
  columns: { on: true, count: 8, width: null, gutter: 20 },
  rows: { on: false, count: 1, height: null, gutter: 0 },
  margin: { on: false, top: 0, left: 0, bottom: 0, right: 0 },
  center: true,
  clear: true,
}

function tracks(lo: number, hi: number, count: number, size: number | null, gutter: number, center: boolean): number[] {
  const n = Math.max(1, Math.round(count))
  const span = hi - lo
  const each = size ?? (span - (n - 1) * gutter) / n
  if (!(each > 0)) return []
  const total = n * each + (n - 1) * gutter
  const start = size !== null && center ? lo + (span - total) / 2 : lo
  const out: number[] = []
  for (let i = 0; i < n; i++) {
    const a = start + i * (each + gutter)
    out.push(a, a + each)
  }
  return out
}

export function guideLayout(spec: GuideLayoutSpec, width: number, height: number, existing: Guides = NONE): Guides {
  const m = spec.margin.on ? spec.margin : { top: 0, left: 0, bottom: 0, right: 0 }
  const left = m.left
  const right = width - m.right
  const top = m.top
  const bottom = height - m.bottom
  const v = spec.columns.on ? tracks(left, right, spec.columns.count, spec.columns.width, spec.columns.gutter, spec.center) : []
  const h = spec.rows.on ? tracks(top, bottom, spec.rows.count, spec.rows.height, spec.rows.gutter, spec.center) : []
  if (spec.margin.on) {
    v.push(left, right)
    h.push(top, bottom)
  }
  const tidy = (list: number[], keep: readonly number[]) =>
    [...new Set([...keep, ...list.map((x) => Math.round(x * 100) / 100)])].sort((a, b) => a - b)
  return { v: tidy(v, spec.clear ? [] : existing.v), h: tidy(h, spec.clear ? [] : existing.h) }
}

export function applyGuideLayout(doc: DocumentSession, spec: GuideLayoutSpec): void {
  setGuides(doc, 'New Guide Layout', guideLayout(spec, doc.snapshot.width, doc.snapshot.height, guidesOf(doc)))
}
