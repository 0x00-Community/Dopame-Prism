import type { DocumentSession } from '../session.ts'
import { store } from '../store.ts'
import { viewport } from './internal.ts'

export function adopt(doc: DocumentSession): void {
  doc.onRedraw = () => viewport.invalidate()
  store.set((s) => ({ docs: [...s.docs, doc], activeDoc: doc.id, status: '' }))
  fit(doc)
}

export function fit(doc = store.doc): void {
  if (!doc) return
  const margin = 24
  const zoom = Math.min((viewport.width - margin * 2) / doc.snapshot.width, (viewport.height - margin * 2) / doc.snapshot.height, 1)
  setZoom(doc, Math.max(zoom, 0.01))
  doc.view.panX = ((viewport.width - doc.snapshot.width * doc.view.zoom) / 2) * viewport.dpr
  doc.view.panY = ((viewport.height - doc.snapshot.height * doc.view.zoom) / 2) * viewport.dpr
  doc.fitted = true
  doc.changed()
  viewport.invalidate()
}

export function fillScreen(doc = store.doc): void {
  if (!doc) return
  setZoom(doc, Math.max(viewport.width / doc.snapshot.width, viewport.height / doc.snapshot.height))
  doc.view.panX = ((viewport.width - doc.snapshot.width * doc.view.zoom) / 2) * viewport.dpr
  doc.view.panY = ((viewport.height - doc.snapshot.height * doc.view.zoom) / 2) * viewport.dpr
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
  const docX = (cssX * dpr - doc.view.panX) / (before * dpr)
  const docY = (cssY * dpr - doc.view.panY) / (before * dpr)
  setZoom(doc, before * factor)
  doc.view.panX = cssX * dpr - docX * doc.view.zoom * dpr
  doc.view.panY = cssY * dpr - docY * doc.view.zoom * dpr
  doc.changed()
  viewport.invalidate()
}

export function actualPixels(): void {
  const doc = store.doc
  if (!doc) return
  zoomAt(1 / doc.view.zoom)
}

export function panBy(dx: number, dy: number): void {
  const doc = store.doc
  if (!doc) return
  doc.view.panX += dx * viewport.dpr
  doc.view.panY += dy * viewport.dpr
  doc.changed()
  viewport.invalidate()
}

export function zoomTo(percent: number): void {
  const doc = store.doc
  if (!doc || !Number.isFinite(percent) || percent <= 0) return
  zoomAt(percent / 100 / doc.view.zoom)
}
