import { store } from '../state/store.ts'
import type { BlurPin, FilterPreview } from '../model/types.ts'
import { finishWorkerFilter, previewWorkerFilter } from './filters.ts'
import { guardLayer } from './guard.ts'
import { viewport } from './internal.ts'

let timer: ReturnType<typeof setTimeout> | null = null

function filterOf(pins: readonly BlurPin[]): FilterPreview {
  return { kind: 'field_blur', radius: 1, blurPins: pins }
}

function schedule(): void {
  if (timer) clearTimeout(timer)
  timer = setTimeout(() => {
    timer = null
    const f = store.state.fieldBlur
    if (f) void previewWorkerFilter(f.pins.some((p) => p.blur > 0) ? filterOf(f.pins) : null)
  }, 250)
}

export function beginFieldBlur(): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, {
    group: 'use Field Blur',
    hidden: 'use Field Blur',
    text: 'using Field Blur',
    mask: 'Blur Gallery on layer masks is not supported yet.',
    locks: { verb: 'use Field Blur', refuse: ['pixels'] },
  })
  if (!layer) return
  const { width, height } = doc.snapshot
  store.set({ fieldBlur: { pins: [{ x: width / 2, y: height / 2, blur: 15 }], selected: 0 }, menu: null })
  schedule()
  viewport.invalidate()
}

function set(pins: readonly BlurPin[], selected: number, preview = true): void {
  store.set({ fieldBlur: { pins, selected } })
  if (preview) schedule()
  viewport.invalidate()
}

export function addFieldPin(x: number, y: number): void {
  const f = store.state.fieldBlur
  if (!f || f.pins.length >= 64) return
  set([...f.pins, { x, y, blur: 0 }], f.pins.length)
}

export function moveFieldPin(index: number, x: number, y: number, preview: boolean): void {
  const f = store.state.fieldBlur
  if (!f) return
  set(
    f.pins.map((p, i) => (i === index ? { ...p, x, y } : p)),
    index,
    preview,
  )
}

export function setFieldPinBlur(blur: number): void {
  const f = store.state.fieldBlur
  if (!f) return
  set(
    f.pins.map((p, i) => (i === f.selected ? { ...p, blur } : p)),
    f.selected,
  )
}

export function removeFieldPin(index: number): void {
  const f = store.state.fieldBlur
  if (!f || f.pins.length <= 1) return
  set(
    f.pins.filter((_, i) => i !== index),
    0,
  )
}

export function selectFieldPin(index: number): void {
  const f = store.state.fieldBlur
  if (f) set(f.pins, index, false)
}

export function commitFieldBlur(): void {
  const f = store.state.fieldBlur
  if (!f) return
  if (timer) clearTimeout(timer)
  timer = null
  store.set({ fieldBlur: null })
  if (f.pins.some((p) => p.blur > 0)) void finishWorkerFilter(filterOf(f.pins))
  else void previewWorkerFilter(null)
  viewport.invalidate()
}

export function cancelFieldBlur(): void {
  if (timer) clearTimeout(timer)
  timer = null
  store.set({ fieldBlur: null })
  void previewWorkerFilter(null)
  viewport.invalidate()
}
