import { isAdjustment, isGroup, QUICK_MASK_LAYER } from '../layerTree.ts'
import type { DocumentSession } from '../session.ts'
import { store } from '../store.ts'
import { op } from '../ops.ts'
import type { LayerNode, LockName, Rect, Rgb } from '../types.ts'
import { lockRefusal, commitLocal, guarded, channelArg } from './internal.ts'

export interface LayerGuard {
  readonly group?: string
  readonly hidden?: string
  readonly text?: string
  readonly mask?: string
  // refuse when any of these locks applies (own or a containing group's); `verb` completes "Could not …"
  readonly locks?: { readonly verb: string; readonly refuse: readonly LockName[] }
}

export function guardLayer(doc: DocumentSession, guard: LayerGuard): LayerNode | null {
  const layer = doc.activeLayer
  if (!layer) return null
  const refuse = (status: string) => {
    store.set({ status })
    return null
  }
  // In Quick Mask mode paint goes to the channel, whatever the layer is.
  if (doc.channelTarget) return guard.mask ? refuse('This command does not work in Quick Mask mode yet.') : layer
  // A group's mask paints like any mask; the group itself has no pixels.
  if (guard.group && isGroup(layer) && !doc.maskTarget) return refuse(`Could not ${guard.group} because the target layer is a group.`)
  if (guard.group && isAdjustment(layer) && !doc.maskTarget) return refuse(`Could not ${guard.group} because the target layer is an adjustment layer.`)
  if (guard.hidden && !layer.visible) return refuse(`Could not ${guard.hidden} because the target layer is hidden.`)
  if (guard.mask && doc.maskTarget) return refuse(guard.mask)
  if (guard.text && layer.kind === 'text' && !doc.maskTarget) return refuse(`This type layer must be rasterized before ${guard.text} (Layer > Rasterize Type).`)
  if (guard.text && layer.kind === 'shape' && !doc.maskTarget) return refuse(`This shape layer must be rasterized before ${guard.text} (Layer > Rasterize Shape).`)
  if (guard.text && layer.kind === 'fill' && !doc.maskTarget) return refuse(`This fill layer must be rasterized before ${guard.text} (Layer > Rasterize Fill Content).`)
  if (guard.locks && lockRefusal(doc, layer.id, guard.locks.refuse)) return refuse(`Could not ${guard.locks.verb} because the layer is locked.`)
  return layer
}

export interface StrokeCommit {
  readonly tool: 'brush' | 'eraser' | 'clone' | 'heal' | 'spot_heal' | 'dodge' | 'burn' | 'sponge' | 'blur' | 'sharpen' | 'smudge' | 'history'
  readonly source?: { readonly dx: number; readonly dy: number }
  readonly finger?: boolean
  readonly source_step?: number
  readonly range?: 'shadows' | 'midtones' | 'highlights'
  readonly mode?: 'saturate' | 'desaturate'
  readonly color: Rgb
  readonly size: number
  readonly hardness: number
  readonly angle?: number
  readonly roundness?: number
  readonly opacity: number
  readonly flow: number
  readonly clip: Rect | null
  readonly dabs: readonly number[]
}

export function commitStroke(doc: DocumentSession, layerId: string, stroke: StrokeCommit, onMask: boolean): void {
  const labels = { eraser: 'Eraser', clone: 'Clone Stamp', heal: 'Healing Brush', spot_heal: 'Spot Healing Brush', dodge: 'Dodge Tool', burn: 'Burn Tool', sponge: 'Sponge Tool', blur: 'Blur Tool', sharpen: 'Sharpen Tool', smudge: 'Smudge Tool', history: 'History Brush', brush: 'Brush Tool' } as const
  const label = labels[stroke.tool]
  if (doc.channelTarget) {
    const args = { ...stroke, color: [...stroke.color], ...channelArg(doc) }
    void commitLocal(doc, label, [op('stroke.apply', layerId, args)], QUICK_MASK_LAYER, true)
    return
  }
  const args = { ...stroke, color: [...stroke.color], ...(onMask ? ({ channel: 'mask' } as const) : {}) }
  // The Healing Brush previews as a clone and Smudge on the GPU; the worker's pixels replace them.
  if (stroke.tool === 'heal' || stroke.tool === 'spot_heal' || stroke.tool === 'smudge') {
    void guarded(() => doc.commit(label, [op('stroke.apply', layerId, args)]))
    return
  }
  void commitLocal(doc, label, [op('stroke.apply', layerId, args)], layerId, onMask)
}
