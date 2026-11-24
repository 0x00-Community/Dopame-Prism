import { guarded } from './actions/internal.ts'
import { op } from './ops.ts'
import { store } from './store.ts'
import type { DocumentSession } from './session.ts'
import type { Guides } from './types.ts'

export type { Guides } from './types.ts'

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

export function clearGuides(doc: DocumentSession): void {
  const g = guidesOf(doc)
  if (g.h.length || g.v.length) setGuides(doc, 'Clear Guides', NONE)
}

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

function gridStep(): number | null {
  const s = store.state
  return s.showGrid && s.snapGrid ? s.gridSpacing / Math.max(1, s.gridSubdivisions) : null
}

function targets(doc: DocumentSession, axis: 'x' | 'y', value = 0): number[] {
  const g = guidesOf(doc)
  const edge = axis === 'x' ? doc.snapshot.width : doc.snapshot.height
  const step = gridStep()
  const grid = step ? [Math.floor(value / step) * step, Math.ceil(value / step) * step] : []
  return [...(store.state.showGuides ? (axis === 'x' ? g.v : g.h) : []), 0, edge, ...grid]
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
