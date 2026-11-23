import { store } from './store.ts'
import type { DocumentSession } from './session.ts'

// Guides (View > Show > Guides): horizontal ones at document y, vertical ones at
// document x, kept per open document in the page (not saved or recovered in v1).
export interface Guides {
  readonly h: readonly number[]
  readonly v: readonly number[]
}

const NONE: Guides = { h: [], v: [] }
// Snapping reaches this many screen pixels, as in Photoshop.
const SNAP_PX = 8

export function guidesOf(doc: DocumentSession | null | undefined): Guides {
  return (doc && store.state.guides[doc.id]) || NONE
}

function setGuides(doc: DocumentSession, next: Guides): void {
  store.set((s) => ({ guides: { ...s.guides, [doc.id]: next } }))
}

export function addGuide(doc: DocumentSession, axis: 'h' | 'v', pos: number): void {
  const g = guidesOf(doc)
  setGuides(doc, { ...g, [axis]: [...g[axis], pos] })
}

export function moveGuide(doc: DocumentSession, axis: 'h' | 'v', index: number, pos: number | null): void {
  const g = guidesOf(doc)
  const list = [...g[axis]]
  if (pos === null) list.splice(index, 1)
  else list[index] = pos
  setGuides(doc, { ...g, [axis]: list })
}

export function clearGuides(doc: DocumentSession): void {
  setGuides(doc, NONE)
}

// The guide under a document point, within 4 screen pixels.
export function guideAt(doc: DocumentSession, x: number, y: number): { axis: 'h' | 'v'; index: number } | null {
  if (!store.state.showGuides) return null
  const g = guidesOf(doc)
  const reach = 4 / doc.view.zoom
  const v = g.v.findIndex((gx) => Math.abs(gx - x) <= reach)
  if (v >= 0) return { axis: 'v', index: v }
  const h = g.h.findIndex((gy) => Math.abs(gy - y) <= reach)
  if (h >= 0) return { axis: 'h', index: h }
  return null
}

// The grid's finest step (gridlines and subdivisions), when it is shown and snapped to.
function gridStep(): number | null {
  const s = store.state
  return s.showGrid && s.snapGrid ? s.gridSpacing / Math.max(1, s.gridSubdivisions) : null
}

// Snap targets along one axis near `value`: the guides, the canvas edges and, with the
// grid shown, the nearest gridline or subdivision.
function targets(doc: DocumentSession, axis: 'x' | 'y', value = 0): number[] {
  const g = guidesOf(doc)
  const edge = axis === 'x' ? doc.snapshot.width : doc.snapshot.height
  const step = gridStep()
  const grid = step ? [Math.floor(value / step) * step, Math.ceil(value / step) * step] : []
  return [...(store.state.showGuides ? (axis === 'x' ? g.v : g.h) : []), 0, edge, ...grid]
}

// A coordinate pulled onto the nearest target within reach (View > Snap).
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

// The shift that brings the nearest of `edges` onto a target within reach (0 if none).
export function snapShift(doc: DocumentSession, axis: 'x' | 'y', edges: readonly number[]): number {
  if (!store.state.snap) return 0
  const reach = SNAP_PX / doc.view.zoom
  let shift = 0
  let dist = reach
  for (const e of edges) {
    for (const t of targets(doc, axis, e)) {
      const d = Math.abs(t - e)
      if (d <= dist) {
        dist = d
        shift = t - e
      }
    }
  }
  return Math.round(shift)
}
