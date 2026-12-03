import type { DuotoneInk } from '../../model/duotone.ts'
import { store } from '../../state/store.ts'
import { recordStep } from '../../state/presets/macroStore.ts'
import { op } from '../../model/ops.ts'
import type { Rgba } from '../../model/types.ts'
import { guarded, topLevel } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { fit } from '../core/view.ts'
import { apply3, homography, type Quad } from '../../model/geometry/projective.ts'
import { notify } from '../../state/notify.ts'
import type { DocumentSession } from '../../session/session.ts'

export async function trimImage(basis: 'transparent' | 'topLeft' | 'bottomRight', sides: { top: boolean; bottom: boolean; left: boolean; right: boolean }, doc: DocumentSession | null = store.doc): Promise<void> {
  if (!doc) return
  const based_on = basis === 'topLeft' ? 'top_left' : basis === 'bottomRight' ? 'bottom_right' : 'transparent'
  recordStep('Trim', { kind: 'trim', basis, sides })
  await guarded(() => doc.commit('Trim', [op('canvas.trim', '', { based_on, ...sides })])).then(() => fit(doc))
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

export function resizeImage(width: number, height: number, resample: 'bicubic' | 'bilinear' | 'nearest', doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  recordStep('Image Size', { kind: 'imageSize', width, height, resample })
  void guarded(() => doc.commit('Image Size', [op('image.resize', '', { width, height, resample })]))
}

export function resizeCanvas(width: number, height: number, anchor: readonly [number, number], doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  recordStep('Canvas Size', { kind: 'canvasSize', width, height, anchor: [anchor[0], anchor[1]] })
  const fill: Rgba | undefined = doc.layers[0]?.name === 'Background' ? [...store.state.bg, 255] : undefined
  void guarded(() => doc.commit('Canvas Size', [op('canvas.resize', '', { width, height, anchor: [anchor[0], anchor[1]], ...(fill ? { fill } : {}) })]))
}

export function setIndexedColor(palette: string, colors: number, dither: 'none' | 'diffusion'): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit('Indexed Color', [op('image.mode', '', { color: 'indexed', palette, colors, dither })]))
}

export async function setDuotone(inks: readonly DuotoneInk[]): Promise<void> {
  const doc = store.doc
  if (!doc) return
  await guarded(() => doc.commit('Duotone', [op('image.mode', '', { color: 'duotone', inks })]))
}

export interface BitmapOptions {
  readonly method: 'threshold' | 'pattern' | 'diffusion' | 'halftone'
  readonly frequency?: number
  readonly angle?: number
  readonly shape?: 'round' | 'ellipse' | 'line' | 'square' | 'cross' | 'diamond'
}

export function setBitmap(options: BitmapOptions): void {
  const doc = store.doc
  if (!doc) return
  const all = topLevel(doc)
  const flat = all.length === 1 && all[0]!.kind === 'raster'
  const flatten = flat ? [] : [op('layer.merge', all[0]!.id, { with: all.slice(1).map((n) => n.id), background: [255, 255, 255], name: 'Background' })]
  void guarded(() => doc.commit('Bitmap', [...flatten, op('image.mode', '', { color: 'bitmap', ...options })]))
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

export function rotateImage(rotation: 'cw90' | 'ccw90' | '180' | 'flip_h' | 'flip_v', doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const labels = { cw90: 'Rotate 90° Clockwise', ccw90: 'Rotate 90° Counter Clockwise', '180': 'Rotate 180°', flip_h: 'Flip Canvas Horizontal', flip_v: 'Flip Canvas Vertical' }
  recordStep(labels[rotation], { kind: 'rotate', rotation })
  void guarded(() => doc.commit(labels[rotation], [op('image.rotate', '', { rotation })])).then(() => fit(doc))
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

export function cropToSelection(doc: DocumentSession | null = store.doc): void {
  const sel = doc?.selection
  if (!doc || !sel) return
  recordStep('Crop', { kind: 'cropToSelection' })
  void guarded(() => doc.commit('Crop', [op('canvas.crop', '', { x: sel.x, y: sel.y, w: sel.w, h: sel.h })])).then(() => fit(doc))
}

export function setPerspectiveCrop(quad: Quad | null): void {
  store.set({ perspCrop: quad })
  viewport.invalidate()
}

export function perspectiveCropSize(quad: Quad): { w: number; h: number } {
  const len = (a: readonly [number, number], b: readonly [number, number]) => Math.hypot(a[0] - b[0], a[1] - b[1])
  return {
    w: Math.max(1, Math.round((len(quad[0], quad[1]) + len(quad[3], quad[2])) / 2)),
    h: Math.max(1, Math.round((len(quad[0], quad[3]) + len(quad[1], quad[2])) / 2)),
  }
}

export function commitPerspectiveCrop(): void {
  const doc = store.doc
  const quad = store.state.perspCrop
  if (!doc || !quad) return
  const size = store.state.perspSize ?? perspectiveCropSize(quad)
  const matrix = homography(quad, [
    [0, 0],
    [size.w, 0],
    [size.w, size.h],
    [0, size.h],
  ])
  if (!matrix || !Number.isFinite(apply3(matrix, quad[0][0], quad[0][1])[0])) {
    notify('refusal', 'The crop corners do not make a valid shape.')
    return
  }
  store.set({ perspCrop: null })
  void guarded(() => doc.commit('Perspective Crop', [op('canvas.perspective_crop', '', { matrix: [...matrix], width: size.w, height: size.h })])).then(() => fit())
}

export type ColorModeName = 'rgb' | 'gray' | 'indexed' | 'duotone' | 'bitmap'

export function modeChangePlan(from: ColorModeName, to: 'rgb' | 'gray'): ('rgb' | 'gray')[] {
  if (from === to) return []
  if (to === 'rgb') return from === 'bitmap' ? ['gray', 'rgb'] : ['rgb']
  return from === 'indexed' ? ['rgb', 'gray'] : ['gray']
}

export function conditionalModeChange(sources: readonly ColorModeName[], target: 'rgb' | 'gray'): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const from = (doc.snapshot.color_mode ?? 'rgb') as ColorModeName
    if (!sources.includes(from)) {
      notify('refusal', `Conditional Mode Change: ${from} is not a source mode, nothing changed.`)
      return
    }
    const steps = modeChangePlan(from, target)
    for (const mode of steps) await doc.commit(mode === 'gray' ? 'Grayscale' : 'RGB Color', [op('image.mode', '', { color: mode })])
    store.set({ status: steps.length ? `Conditional Mode Change: ${from} → ${target}` : `Conditional Mode Change: already ${target}` })
  }) as Promise<void>
}
