import { store } from '../store.ts'
import { recordStep } from '../macroStore.ts'
import { op } from '../ops.ts'
import type { Rgba } from '../types.ts'
import { viewport, guarded } from './internal.ts'
import { fit } from './view.ts'

export async function trimImage(basis: 'transparent' | 'topLeft' | 'bottomRight', sides: { top: boolean; bottom: boolean; left: boolean; right: boolean }): Promise<void> {
  const doc = store.doc
  if (!doc) return
  const based_on = basis === 'topLeft' ? 'top_left' : basis === 'bottomRight' ? 'bottom_right' : 'transparent'
  recordStep('Trim', { kind: 'trim', basis, sides })
  await guarded(() => doc.commit('Trim', [op('canvas.trim', '', { based_on, ...sides })])).then(() => fit())
}

export function setCrop(rect: { x: number; y: number; w: number; h: number } | null): void {
  store.set({ crop: rect })
  viewport.invalidate()
}

export function cancelCrop(): void {
  const doc = store.doc
  setCrop(doc ? { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height } : null)
}

export function commitCrop(): void {
  const doc = store.doc
  const crop = store.state.crop
  if (!doc || !crop) return
  const full = crop.x === 0 && crop.y === 0 && crop.w === doc.snapshot.width && crop.h === doc.snapshot.height
  if (full || crop.w < 1 || crop.h < 1) return
  store.set({ crop: null })
  void guarded(() => doc.commit('Crop', [op('canvas.crop', '', { ...crop, delete_cropped: store.state.cropDelete })])).then(() => {
    if (store.state.tool === 'crop' && store.doc) setCrop({ x: 0, y: 0, w: store.doc.snapshot.width, h: store.doc.snapshot.height })
  })
}

export function resizeImage(width: number, height: number, resample: 'bicubic' | 'bilinear' | 'nearest'): void {
  const doc = store.doc
  if (!doc) return
  recordStep('Image Size', { kind: 'imageSize', width, height, resample })
  void guarded(() => doc.commit('Image Size', [op('image.resize', '', { width, height, resample })]))
}

export function resizeCanvas(width: number, height: number, anchor: readonly [number, number]): void {
  const doc = store.doc
  if (!doc) return
  recordStep('Canvas Size', { kind: 'canvasSize', width, height, anchor: [anchor[0], anchor[1]] })
  const fill: Rgba | undefined = doc.layers[0]?.name === 'Background' ? [...store.state.bg, 255] : undefined
  void guarded(() => doc.commit('Canvas Size', [op('canvas.resize', '', { width, height, anchor: [anchor[0], anchor[1]], ...(fill ? { fill } : {}) })]))
}

export function setColorMode(mode: 'rgb' | 'gray'): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit(mode === 'gray' ? 'Grayscale' : 'RGB Color', [op('image.mode', '', { color: mode })]))
}

export function setBitDepth(depth: 8 | 16): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit(`${depth} Bits/Channel`, [op('image.mode', '', { depth })]))
}

export function rotateImage(rotation: 'cw90' | 'ccw90' | '180' | 'flip_h' | 'flip_v'): void {
  const doc = store.doc
  if (!doc) return
  const labels = { cw90: 'Rotate 90° Clockwise', ccw90: 'Rotate 90° Counter Clockwise', '180': 'Rotate 180°', flip_h: 'Flip Canvas Horizontal', flip_v: 'Flip Canvas Vertical' }
  recordStep(labels[rotation], { kind: 'rotate', rotation })
  void guarded(() => doc.commit(labels[rotation], [op('image.rotate', '', { rotation })])).then(() => fit())
}

export function rotateArbitrary(angle: number): void {
  const doc = store.doc
  if (!doc || !Number.isFinite(angle) || angle === 0) return
  const fill: Rgba | undefined = doc.layers[0]?.name === 'Background' ? [...store.state.bg, 255] : undefined
  const label = 'Rotate Canvas'
  void guarded(() => doc.commit(label, [op('image.rotate', '', { rotation: 'arbitrary', angle, ...(fill ? { fill } : {}) })])).then(() => fit())
}

export function revealAll(): void {
  const doc = store.doc
  if (!doc) return
  const fill: Rgba | undefined = doc.layers[0]?.name === 'Background' ? [...store.state.bg, 255] : undefined
  void guarded(() => doc.commit('Reveal All', [op('canvas.reveal_all', '', fill ? { fill } : {})])).then(() => fit())
}

export function cropToSelection(): void {
  const doc = store.doc
  const sel = doc?.selection
  if (!doc || !sel) return
  recordStep('Crop', { kind: 'cropToSelection' })
  void guarded(() => doc.commit('Crop', [op('canvas.crop', '', { x: sel.x, y: sel.y, w: sel.w, h: sel.h })])).then(() => fit())
}
