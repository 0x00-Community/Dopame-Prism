import { store } from '../store.ts'
import { recordStep } from '../macroStore.ts'
import { op } from '../ops.ts'
import type { Rgba } from '../types.ts'
import { viewport, guarded } from './internal.ts'
import { fit } from './view.ts'

export async function trimImage(basis: 'transparent' | 'topLeft' | 'bottomRight', sides: { top: boolean; bottom: boolean; left: boolean; right: boolean }): Promise<void> {
  const doc = store.doc
  if (!doc) return
  const w = doc.snapshot.width
  const h = doc.snapshot.height
  const px = await doc.readComposite({ x: 0, y: 0, w, h }, 0)
  const ref = basis === 'topLeft' ? 0 : (w * h - 1) * 4
  const differs = (i: number): boolean =>
    basis === 'transparent' ? px[i + 3]! > 0 : px[i] !== px[ref] || px[i + 1] !== px[ref + 1] || px[i + 2] !== px[ref + 2] || px[i + 3] !== px[ref + 3]
  let x0 = w
  let y0 = h
  let x1 = -1
  let y1 = -1
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      if (!differs((y * w + x) * 4)) continue
      if (x < x0) x0 = x
      if (x > x1) x1 = x
      if (y < y0) y0 = y
      y1 = y
    }
  }
  if (x1 < 0) {
    store.set({ status: 'Could not trim because the whole image would be removed.' })
    return
  }
  const left = sides.left ? x0 : 0
  const top = sides.top ? y0 : 0
  const right = sides.right ? x1 + 1 : w
  const bottom = sides.bottom ? y1 + 1 : h
  if (left === 0 && top === 0 && right === w && bottom === h) {
    store.set({ status: 'Nothing to trim.' })
    return
  }
  recordStep('Trim', { kind: 'trim', basis, sides })
  void guarded(() => doc.commit('Trim', [op('canvas.crop', '', { x: left, y: top, w: right - left, h: bottom - top })])).then(() => fit())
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
  void guarded(() => doc.commit('Crop', [op('canvas.crop', '', { ...crop })])).then(() => {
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

export function cropToSelection(): void {
  const doc = store.doc
  const sel = doc?.selection
  if (!doc || !sel) return
  recordStep('Crop', { kind: 'cropToSelection' })
  void guarded(() => doc.commit('Crop', [op('canvas.crop', '', { x: sel.x, y: sel.y, w: sel.w, h: sel.h })])).then(() => fit())
}
