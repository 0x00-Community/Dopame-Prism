import type { BlurPin } from '../../model/types.ts'
import { store } from '../../state/store.ts'
import { blurGallery } from './blurGallery.ts'

const field = blurGallery({
  key: 'fieldBlur',
  name: 'Field Blur',
  init: (width, height) => ({ pins: [{ x: width / 2, y: height / 2, blur: 15 }], selected: 0 }),
  filterOf: (f) => (f.pins.some((p) => p.blur > 0) ? { kind: 'field_blur', radius: 1, blurPins: f.pins } : null),
})

export const beginFieldBlur = field.begin
export const commitFieldBlur = field.commit
export const cancelFieldBlur = field.cancel

function set(pins: readonly BlurPin[], selected: number, preview = true): void {
  field.set({ pins, selected }, preview)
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
