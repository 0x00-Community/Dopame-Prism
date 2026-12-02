import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import { guarded, lockBlocks } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { notify } from '../../state/notify.ts'

function pixelTarget(what: string): NonNullable<typeof store.doc> | null {
  const doc = store.doc
  if (!doc) return null
  if (doc.maskTarget || doc.channelTarget) {
    notify('refusal', `The ${what} works on layer pixels only.`)
    return null
  }
  if (lockBlocks(doc, ['pixels'], `use the ${what}`)) return null
  return doc
}

export function patchSelection(dx: number, dy: number): void {
  const doc = pixelTarget('Patch Tool')
  if (!doc || (dx === 0 && dy === 0)) return
  if (!doc.selection) {
    notify('refusal', 'Draw a selection around the area to patch first.')
    return
  }
  const mode = store.state.patch.mode
  const ops = [op('patch.apply', doc.activeLayerId, { dx, dy, mode })]
  if (mode === 'destination') ops.push(op('selection.translate', '', { dx, dy }))
  void guarded(() => doc.commit('Patch Tool', ops)).then(() => viewport.invalidate())
}

export function contentAwareMove(dx: number, dy: number): void {
  const doc = pixelTarget('Content-Aware Move Tool')
  if (!doc || (dx === 0 && dy === 0)) return
  if (!doc.selection) {
    notify('refusal', 'Select the object to move first.')
    return
  }
  const extend = store.state.caMove === 'extend'
  const seed = Math.floor(Math.random() * 0x7fffffff)
  const ops = [op('patch.apply', doc.activeLayerId, { dx, dy, mode: 'destination' })]
  if (!extend) ops.push(op('fill.content_aware', doc.activeLayerId, { seed }))
  ops.push(op('selection.translate', '', { dx, dy }))
  store.set({ status: 'Content-Aware Move…' })
  void guarded(() => doc.commit('Content-Aware Move Tool', ops)).then(() => {
    store.set({ status: '' })
    viewport.invalidate()
  })
}

export function matting(mode: 'defringe' | 'remove_black' | 'remove_white', width = 1): void {
  const doc = pixelTarget('Matting command')
  if (!doc) return
  const label = mode === 'defringe' ? 'Defringe' : mode === 'remove_black' ? 'Remove Black Matte' : 'Remove White Matte'
  void guarded(() => doc.commit(label, [op('layer.matting', doc.activeLayerId, { mode, ...(mode === 'defringe' ? { width } : {}) })]))
}

export function fixRedEye(x: number, y: number): void {
  const doc = pixelTarget('Red Eye Tool')
  if (!doc) return
  const { pupil, darken } = store.state.redEye
  void guarded(() => doc.commit('Red Eye Tool', [op('red_eye.apply', doc.activeLayerId, { x: Math.floor(x), y: Math.floor(y), pupil, darken })]))
}
