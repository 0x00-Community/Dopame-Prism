import { store } from '../store.ts'
import { op, type EditOp } from '../ops.ts'
import type { DocumentSession } from '../session.ts'
import { finishWorkerOp, previewWorkerOp } from './filters.ts'
import { guardLayer } from './guard.ts'
import { viewport } from './internal.ts'

export type Sampling = 'auto' | 'rectangular' | 'custom'

export interface CaFill {
  readonly sampling: Sampling
  readonly output: 'current' | 'new_layer'
  readonly brush: number
  readonly seed: number
  readonly version: number
}

let custom: Uint8Array | null = null
let dirty: { x0: number; y0: number; x1: number; y1: number } | null = null

export function takeSampleDirty(): { x: number; y: number; w: number; h: number } | null {
  const d = dirty
  dirty = null
  return d ? { x: d.x0, y: d.y0, w: d.x1 - d.x0, h: d.y1 - d.y0 } : null
}
let previewed = false

function hole(doc: DocumentSession, x: number, y: number): boolean {
  return doc.selected(x, y)
}

export function sampleMask(doc: DocumentSession, s: CaFill): Uint8Array {
  const { width, height } = doc.snapshot
  if (s.sampling === 'custom' && custom && custom.length === width * height) return custom
  const out = new Uint8Array(width * height)
  const sel = doc.selection
  if (!sel) return out
  const pad = s.sampling === 'auto' ? Math.max(64, sel.w, sel.h) : Math.max(16, Math.round(Math.max(sel.w, sel.h) / 2))
  const x0 = Math.max(0, sel.x - pad)
  const y0 = Math.max(0, sel.y - pad)
  const x1 = Math.min(width, sel.x + sel.w + pad)
  const y1 = Math.min(height, sel.y + sel.h + pad)
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) if (!hole(doc, x + 0.5, y + 0.5)) out[y * width + x] = 255
  return out
}

export function beginContentAwareFill(): void {
  const doc = store.doc
  if (!doc) return
  if (!doc.selection) {
    store.set({ status: 'Content-Aware Fill needs a selection around what to replace.' })
    return
  }
  const layer = guardLayer(doc, { group: 'use Content-Aware Fill', hidden: 'use Content-Aware Fill', text: 'using Content-Aware Fill', mask: 'Content-Aware Fill works on layer pixels only.', locks: { verb: 'use Content-Aware Fill', refuse: ['pixels'] } })
  if (!layer) return
  custom = null
  previewed = false
  store.set({ caFill: { sampling: 'auto', output: 'current', brush: 40, seed: Math.floor(Math.random() * 0x7fffffff), version: 0 }, menu: null })
  viewport.invalidate()
}

export function updateContentAwareFill(patch: Partial<Omit<CaFill, 'version'>>): void {
  const s = store.state.caFill
  const doc = store.doc
  if (!s || !doc) return
  if (patch.sampling === 'custom' && s.sampling !== 'custom') custom = new Uint8Array(sampleMask(doc, s))
  store.set({ caFill: { ...s, ...patch, version: s.version + 1 } })
  viewport.invalidate()
}

export function paintSample(x: number, y: number, add: boolean): void {
  const s = store.state.caFill
  const doc = store.doc
  if (!s || !doc) return
  const fresh = s.sampling !== 'custom' || !custom
  if (fresh) custom = new Uint8Array(sampleMask(doc, s))
  const mask = custom!
  const { width, height } = doc.snapshot
  const r = s.brush / 2
  const bx0 = Math.max(0, Math.floor(x - r))
  const by0 = Math.max(0, Math.floor(y - r))
  const bx1 = Math.min(width - 1, Math.ceil(x + r))
  const by1 = Math.min(height - 1, Math.ceil(y + r))
  if (!fresh) dirty = dirty ? { x0: Math.min(dirty.x0, bx0), y0: Math.min(dirty.y0, by0), x1: Math.max(dirty.x1, bx1 + 1), y1: Math.max(dirty.y1, by1 + 1) } : { x0: bx0, y0: by0, x1: bx1 + 1, y1: by1 + 1 }
  for (let yy = by0; yy <= by1; yy++) {
    for (let xx = bx0; xx <= bx1; xx++) {
      if ((xx + 0.5 - x) ** 2 + (yy + 0.5 - y) ** 2 > r * r) continue
      mask[yy * width + xx] = add && !hole(doc, xx + 0.5, yy + 0.5) ? 255 : 0
    }
  }
  store.set({ caFill: { ...s, sampling: 'custom', version: s.version + 1 } })
  viewport.invalidate()
}

function fillEdit(doc: DocumentSession, s: CaFill): EditOp {
  return op('fill.content_aware', doc.activeLayerId, { seed: s.seed, sample: { binary_index: 0 }, output: s.output })
}

export function previewContentAwareFill(): void {
  const s = store.state.caFill
  const doc = store.doc
  if (!s || !doc) return
  previewed = true
  store.set({ status: 'Content-Aware Fill preview…' })
  void previewWorkerOp('Content-Aware Fill', fillEdit(doc, s), sampleMask(doc, s)).then(() => {
    store.set({ status: '' })
    viewport.invalidate()
  })
}

export function commitContentAwareFill(): void {
  const s = store.state.caFill
  const doc = store.doc
  if (!s || !doc) return
  const bin = sampleMask(doc, s)
  store.set({ caFill: null, status: 'Content-Aware Fill…' })
  custom = null
  void finishWorkerOp('Content-Aware Fill', fillEdit(doc, s), bin).then(() => {
    store.set({ status: '' })
    viewport.invalidate()
  })
}

export function cancelContentAwareFill(): void {
  store.set({ caFill: null })
  custom = null
  if (previewed) void previewWorkerOp('Content-Aware Fill', null)
  previewed = false
  viewport.invalidate()
}
