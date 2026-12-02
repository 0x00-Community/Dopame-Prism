import { store } from '../../state/store.ts'
import { gradientWire } from '../../model/gradient.ts'
import { op, type OpArgs } from '../../model/ops.ts'
import { lockBlocks, guarded, channelArg } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'

export function backgroundErase(dabs: readonly number[], first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const { size, hardness } = store.state.eraser
  const { sampling, limits, tolerance, protect } = store.state.bgEraser
  const args: OpArgs['pixels.background_erase'] = { dabs, size, hardness, tolerance, sampling, limits, ...(protect ? { protect: [...store.state.fg] } : {}) }
  return guarded(() => doc.commit('Background Eraser', [op('pixels.background_erase', doc.activeLayerId, args)], { amend: !first })).then(() => viewport.invalidate())
}

export function magicErase(x: number, y: number): void {
  const doc = store.doc
  if (!doc) return
  const m = store.state.magicEraser
  if (x < 0 || y < 0 || x >= doc.snapshot.width || y >= doc.snapshot.height) return
  const layer = guardLayer(doc, { group: 'use the Magic Eraser', mask: 'The Magic Eraser works on layer pixels only.', text: 'erasing it', locks: { verb: 'use the magic eraser', refuse: ['pixels', 'transparent'] } })
  if (!layer) return
  const args: OpArgs['pixels.magic_erase'] = { x, y, tolerance: m.tolerance, contiguous: m.contiguous, antialias: m.antialias, opacity: m.opacity, sample: m.allLayers ? 'composite' : 'layer' }
  const background = layer.parent_id === null && layer.name === 'Background' && doc.layers[0]?.id === layer.id
  const ops = [...(background ? [op('layer.rename', layer.id, { name: 'Layer 0' })] : []), op('pixels.magic_erase', layer.id, args)]
  void guarded(() => doc.commit('Magic Eraser', ops))
}

export function floodFill(x: number, y: number): void {
  const doc = store.doc
  if (!doc) return
  const { fg, bucket } = store.state
  if (x < 0 || y < 0 || x >= doc.snapshot.width || y >= doc.snapshot.height) return
  if (!guardLayer(doc, { group: 'use the Paint Bucket', mask: 'The Paint Bucket does not work on a layer mask yet.', text: 'filling it', locks: { verb: 'use the paint bucket', refuse: ['pixels'] } })) return
  const args: OpArgs['fill.flood'] = {
    x,
    y,
    color: [...fg, Math.round(bucket.opacity * 255)],
    tolerance: bucket.tolerance,
    contiguous: bucket.contiguous,
    sample: bucket.allLayers ? 'composite' : 'layer',
    ...(bucket.mode !== 'normal' ? { blend: bucket.mode } : {}),
    ...(bucket.antialias ? { antialias: true } : {}),
  }
  void guarded(() => doc.commit('Paint Bucket', [op('fill.flood', doc.activeLayerId, args)]))
}

export function applyGradient(x0: number, y0: number, x1: number, y1: number): void {
  const doc = store.doc
  if (!doc || (x0 === x1 && y0 === y1)) return
  const { fg, bg, gradient } = store.state
  const wire = gradientWire(gradient.def, gradient.reverse, fg, bg, gradient.interpolation ?? 'perceptual')
  const args: OpArgs['gradient.apply'] = { kind: gradient.kind, x0, y0, x1, y1, ...wire, opacity: gradient.opacity, ...(gradient.mode !== 'normal' && !doc.maskTarget && !doc.channelTarget ? { blend: gradient.mode } : {}), ...(gradient.dither ? { dither: true } : {}), ...channelArg(doc) }
  if (lockBlocks(doc, ['pixels'], 'use the gradient tool')) return
  void guarded(() => doc.commit('Gradient', [op('gradient.apply', doc.activeLayerId, args)]))
}
