import { alignPan, rotateDelta, unrotateScreen } from '../../model/viewXf.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { viewport } from '../../platform/viewport.ts'
import { setActiveDocument } from './activeDocument.ts'

const panRest = new WeakMap<DocumentSession, [number, number]>()

export function setPan(doc: DocumentSession, x: number, y: number): void {
  const [ax, ay] = alignPan(doc.view, x, y)
  doc.view.panX = ax
  doc.view.panY = ay
  panRest.set(doc, [x - ax, y - ay])
}

export function adopt(doc: DocumentSession): void {
  doc.onRedraw = () => viewport.invalidate()
  setActiveDocument(doc.id, (s) => ({ docs: [...s.docs, doc], status: '' }))
  fit(doc)
}

export async function adoptWhenReady(doc: DocumentSession, prepare: (doc: DocumentSession) => Promise<unknown>): Promise<void> {
  try {
    await prepare(doc)
  } catch (error) {
    doc.close()
    throw error
  }
  adopt(doc)
}

export function fit(doc = store.doc): void {
  if (!doc) return
  const margin = 24
  const zoom = Math.min((viewport.width - margin * 2) / doc.snapshot.width, (viewport.height - margin * 2) / doc.snapshot.height, 1)
  setZoom(doc, Math.max(zoom, 0.01))
  setPan(doc, ((viewport.width - doc.snapshot.width * doc.view.zoom) / 2) * viewport.dpr, ((viewport.height - doc.snapshot.height * doc.view.zoom) / 2) * viewport.dpr)
  doc.fitted = true
  doc.changed()
  viewport.invalidate()
}

export function fillScreen(doc = store.doc): void {
  if (!doc) return
  setZoom(doc, Math.max(viewport.width / doc.snapshot.width, viewport.height / doc.snapshot.height))
  setPan(doc, ((viewport.width - doc.snapshot.width * doc.view.zoom) / 2) * viewport.dpr, ((viewport.height - doc.snapshot.height * doc.view.zoom) / 2) * viewport.dpr)
  doc.fitted = false
  doc.changed()
  viewport.invalidate()
}

function setZoom(doc: DocumentSession, zoom: number): void {
  doc.view.zoom = Math.min(64, Math.max(0.01, zoom))
}

export function zoomAt(factor: number, cssX = viewport.width / 2, cssY = viewport.height / 2, doc = store.doc): void {
  if (!doc) return
  const dpr = viewport.dpr
  const before = doc.view.zoom
  const [ux, uy] = unrotateScreen(doc.view, viewport.width * dpr, viewport.height * dpr, cssX * dpr, cssY * dpr)
  const docX = (ux - doc.view.panX) / (before * dpr)
  const docY = (uy - doc.view.panY) / (before * dpr)
  setZoom(doc, before * factor)
  setPan(doc, ux - docX * doc.view.zoom * dpr, uy - docY * doc.view.zoom * dpr)
  doc.changed()
  viewport.invalidate()
}

export function actualPixels(): void {
  zoomTo(100)
}

export function setRotation(degrees: number, doc = store.doc): void {
  if (!doc || !Number.isFinite(degrees)) return
  const wrapped = ((((degrees + 180) % 360) + 360) % 360) - 180
  const next = Math.round(wrapped * 100) / 100
  const turn = next - doc.view.rotation
  if (turn === 0) return
  const dpr = viewport.dpr
  const w = viewport.width * dpr
  const h = viewport.height * dpr
  const [cx, cy] = unrotateScreen(doc.view, w, h, w / 2, h / 2)
  doc.view.rotation = next
  const [nx, ny] = unrotateScreen(doc.view, w, h, w / 2, h / 2)
  const [rx, ry] = panRest.get(doc) ?? [0, 0]
  setPan(doc, doc.view.panX + rx + nx - cx, doc.view.panY + ry + ny - cy)
  doc.changed()
  viewport.invalidate()
}

export function resetRotation(doc = store.doc): void {
  setRotation(0, doc)
}

export function flipView(doc = store.doc): void {
  if (!doc) return
  doc.view.flip = !doc.view.flip
  doc.view.rotation = doc.view.rotation ? -doc.view.rotation : 0
  doc.changed()
  viewport.invalidate()
  store.set({ status: doc.view.flip ? 'View flipped horizontally (display only).' : 'View flip cleared.' })
}

export function panBy(dx: number, dy: number): void {
  const doc = store.doc
  if (!doc) return
  const [rx, ry] = rotateDelta(doc.view, dx, dy)
  const [ex, ey] = panRest.get(doc) ?? [0, 0]
  setPan(doc, doc.view.panX + ex + rx * viewport.dpr, doc.view.panY + ey + ry * viewport.dpr)
  doc.changed()
  viewport.invalidate()
}

export function zoomTo(percent: number): void {
  const doc = store.doc
  if (!doc || !Number.isFinite(percent) || percent <= 0) return
  zoomAt(percent / 100 / doc.view.zoom)
}

export function matchViews(what: { readonly zoom?: boolean; readonly location?: boolean; readonly rotation?: boolean }): void {
  const active = store.doc
  if (!active) return
  const dpr = viewport.dpr
  const cx = (viewport.width * dpr) / 2
  const cy = (viewport.height * dpr) / 2
  const fx = (cx - active.view.panX) / active.view.zoom / active.snapshot.width
  const fy = (cy - active.view.panY) / active.view.zoom / active.snapshot.height
  let changed = 0
  for (const doc of store.state.docs) {
    if (doc === active) continue
    let px = (cx - doc.view.panX) / doc.view.zoom
    let py = (cy - doc.view.panY) / doc.view.zoom
    if (what.location) {
      px = fx * doc.snapshot.width
      py = fy * doc.snapshot.height
    }
    if (what.zoom) setZoom(doc, active.view.zoom)
    setPan(doc, cx - px * doc.view.zoom, cy - py * doc.view.zoom)
    if (what.rotation && doc.view.rotation !== active.view.rotation) setRotation(active.view.rotation, doc)
    doc.fitted = true
    doc.changed()
    changed += 1
  }
  viewport.invalidate()
  const parts = [what.zoom && 'zoom', what.location && 'location', what.rotation && 'rotation'].filter(Boolean).join(', ')
  store.set({ status: changed ? `Matched ${parts} of ${changed} other document${changed === 1 ? '' : 's'} to ${active.snapshot.name}` : 'Only one document is open.' })
}
