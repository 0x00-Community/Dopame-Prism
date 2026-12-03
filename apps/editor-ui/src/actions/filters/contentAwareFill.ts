import type { CaFill, Sampling } from '../../state/types.ts'
import { store, type AppState } from '../../state/store.ts'
import { op, type EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { finishWorkerOp, previewWorkerOp } from './filters.ts'
import { guardLayer } from '../core/guard.ts'
import { viewport } from '../../platform/viewport.ts'
import { notify } from '../../state/notify.ts'
import type { ModalEdit } from '../core/modal.ts'

interface DirtyBox {
  readonly x0: number
  readonly y0: number
  readonly x1: number
  readonly y1: number
}

function hole(doc: DocumentSession, x: number, y: number): boolean {
  return doc.selected(x, y)
}

type FillSettings = Pick<CaFill, 'color' | 'rotation' | 'scale' | 'mirror'>

const FILL_DEFAULTS: FillSettings = { color: 'default', rotation: 'none', scale: false, mirror: false }

const FILL_KEYS: readonly (keyof FillSettings)[] = ['color', 'rotation', 'scale', 'mirror']

function reach(doc: DocumentSession, bin: Uint8Array): number | null {
  const sel = doc.selection
  if (!sel) return null
  const { width } = doc.snapshot
  let far = 0
  for (let i = 0; i < bin.length; i++) {
    if (!bin[i]) continue
    const x = i % width
    const y = (i - x) / width
    far = Math.max(far, sel.x - x, x + 1 - sel.x - sel.w, sel.y - y, y + 1 - sel.y - sel.h)
  }
  return far > Math.max(64, sel.w, sel.h) ? far : null
}

function fillEdit(doc: DocumentSession, s: CaFill, bin: Uint8Array): EditOp {
  const context = reach(doc, bin)
  const extra = {
    ...(context !== null ? { context } : {}),
    ...(s.color !== 'default' ? { color: s.color } : {}),
    ...(s.rotation !== 'none' ? { rotation: s.rotation } : {}),
    ...(s.scale ? { scale: true } : {}),
    ...(s.mirror ? { mirror: true } : {}),
  }
  return op('fill.content_aware', doc.activeLayerId, { seed: s.seed, sample: { binary_index: 0 }, output: s.output, ...extra })
}

class ContentAwareFillEdit implements ModalEdit {
  readonly id = 'caFill'
  readonly blocksSwitch = 'Content-Aware Fill'
  #custom: Uint8Array | null = null
  #dirty: DirtyBox | null = null
  #previewed = false
  #last: FillSettings & Pick<CaFill, 'output' | 'brush'> = { output: 'current', brush: 40, ...FILL_DEFAULTS }

  readonly active = (s: AppState): boolean => !!s.caFill

  takeSampleDirty(): { x: number; y: number; w: number; h: number } | null {
    const d = this.#dirty
    this.#dirty = null
    return d ? { x: d.x0, y: d.y0, w: d.x1 - d.x0, h: d.y1 - d.y0 } : null
  }

  sampleMask(doc: DocumentSession, s: CaFill): Uint8Array {
    const { width, height } = doc.snapshot
    if (s.sampling === 'custom' && this.#custom && this.#custom.length === width * height) return this.#custom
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

  begin(): void {
    const doc = store.doc
    if (!doc) return
    if (!doc.selection) {
      notify('refusal', 'Content-Aware Fill needs a selection around what to replace.')
      return
    }
    const layer = guardLayer(doc, { group: 'use Content-Aware Fill', hidden: 'use Content-Aware Fill', text: 'using Content-Aware Fill', mask: 'Content-Aware Fill works on layer pixels only.', locks: { verb: 'use Content-Aware Fill', refuse: ['pixels'] } })
    if (!layer) return
    this.#custom = null
    this.#previewed = false
    store.set({ caFill: { ...this.#last, sampling: 'auto', seed: Math.floor(Math.random() * 0x7fffffff), version: 0 }, menu: null })
    viewport.invalidate()
  }

  update(patch: Partial<Omit<CaFill, 'version'>>): void {
    const s = store.state.caFill
    const doc = store.doc
    if (!s || !doc) return
    if (patch.sampling === 'custom' && s.sampling !== 'custom') this.#custom = new Uint8Array(this.sampleMask(doc, s))
    const next = { ...s, ...patch, version: s.version + 1 }
    store.set({ caFill: next })
    this.#remember(next)
    viewport.invalidate()
    if (this.#previewed && FILL_KEYS.some((k) => patch[k] !== undefined && patch[k] !== s[k])) this.preview()
  }

  #remember(s: CaFill): void {
    const { output, brush, color, rotation, scale, mirror } = s
    this.#last = { output, brush, color, rotation, scale, mirror }
  }

  paintSample(x: number, y: number, add: boolean): void {
    const s = store.state.caFill
    const doc = store.doc
    if (!s || !doc) return
    const fresh = s.sampling !== 'custom' || !this.#custom
    if (fresh) this.#custom = new Uint8Array(this.sampleMask(doc, s))
    const mask = this.#custom!
    const { width, height } = doc.snapshot
    const r = s.brush / 2
    const bx0 = Math.max(0, Math.floor(x - r))
    const by0 = Math.max(0, Math.floor(y - r))
    const bx1 = Math.min(width - 1, Math.ceil(x + r))
    const by1 = Math.min(height - 1, Math.ceil(y + r))
    const dirty = this.#dirty
    if (!fresh) this.#dirty = dirty ? { x0: Math.min(dirty.x0, bx0), y0: Math.min(dirty.y0, by0), x1: Math.max(dirty.x1, bx1 + 1), y1: Math.max(dirty.y1, by1 + 1) } : { x0: bx0, y0: by0, x1: bx1 + 1, y1: by1 + 1 }
    for (let yy = by0; yy <= by1; yy++) {
      for (let xx = bx0; xx <= bx1; xx++) {
        if ((xx + 0.5 - x) ** 2 + (yy + 0.5 - y) ** 2 > r * r) continue
        mask[yy * width + xx] = add && !hole(doc, xx + 0.5, yy + 0.5) ? 255 : 0
      }
    }
    store.set({ caFill: { ...s, sampling: 'custom', version: s.version + 1 } })
    viewport.invalidate()
  }

  preview(): void {
    const s = store.state.caFill
    const doc = store.doc
    if (!s || !doc) return
    this.#previewed = true
    store.set({ status: 'Content-Aware Fill preview…' })
    const bin = this.sampleMask(doc, s)
    void previewWorkerOp('Content-Aware Fill', fillEdit(doc, s, bin), bin).then(() => {
      store.set({ status: '' })
      viewport.invalidate()
    })
  }

  readonly commit = (): void => {
    const s = store.state.caFill
    const doc = store.doc
    if (!s || !doc) return
    const bin = this.sampleMask(doc, s)
    store.set({ caFill: null, status: 'Content-Aware Fill…' })
    this.#custom = null
    void finishWorkerOp('Content-Aware Fill', fillEdit(doc, s, bin), bin).then(() => {
      store.set({ status: '' })
      viewport.invalidate()
    })
  }

  readonly cancel = (): void => {
    store.set({ caFill: null })
    this.#custom = null
    if (this.#previewed) void previewWorkerOp('Content-Aware Fill', null)
    this.#previewed = false
    viewport.invalidate()
  }
}

export const caFillEdit = new ContentAwareFillEdit()

export function takeSampleDirty(): { x: number; y: number; w: number; h: number } | null {
  return caFillEdit.takeSampleDirty()
}

export function sampleMask(doc: DocumentSession, s: CaFill): Uint8Array {
  return caFillEdit.sampleMask(doc, s)
}

export function beginContentAwareFill(): void {
  caFillEdit.begin()
}

export function updateContentAwareFill(patch: Partial<Omit<CaFill, 'version'>>): void {
  caFillEdit.update(patch)
}

export function paintSample(x: number, y: number, add: boolean): void {
  caFillEdit.paintSample(x, y, add)
}

export function previewContentAwareFill(): void {
  caFillEdit.preview()
}

export function commitContentAwareFill(): void {
  caFillEdit.commit()
}

export function cancelContentAwareFill(): void {
  caFillEdit.cancel()
}
