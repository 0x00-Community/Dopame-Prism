import { isAdjustment, isGroup, QUICK_MASK_LAYER } from '../../model/layerTree.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { LayerNode, LockName, Rect, Rgb } from '../../model/types.ts'
import { lockRefusal, commitLocal, guarded, channelArg } from './internal.ts'
import type { ReplaceMode, SpotHealType } from '../../model/ops.ts'
import { notify } from '../../state/notify.ts'

export interface LayerGuard {
  readonly group?: string
  readonly hidden?: string
  readonly text?: string
  readonly mask?: string
  readonly locks?: { readonly verb: string; readonly refuse: readonly LockName[] }
  readonly smartFilters?: boolean
}

export function guardLayer(doc: DocumentSession, guard: LayerGuard): LayerNode | null {
  const layer = doc.activeLayer
  if (!layer) return null
  const refuse = (status: string) => {
    notify('refusal', status)
    return null
  }
  if (doc.channelTarget) return guard.mask ? refuse(doc.quickMask ? 'This command does not work in Quick Mask mode yet.' : 'This command does not work on an alpha channel yet.') : layer
  if (guard.group && isGroup(layer) && !doc.maskTarget) return refuse(`Could not ${guard.group} because the target layer is a group.`)
  if (guard.group && isAdjustment(layer) && !doc.maskTarget) return refuse(`Could not ${guard.group} because the target layer is an adjustment layer.`)
  if (guard.hidden && !layer.visible) return refuse(`Could not ${guard.hidden} because the target layer is hidden.`)
  if (guard.mask && doc.maskTarget) return refuse(guard.mask)
  if (guard.text && layer.kind === 'text' && !doc.maskTarget) return refuse(`This type layer must be rasterized before ${guard.text} (Layer > Rasterize Type).`)
  if (guard.text && layer.kind === 'shape' && !doc.maskTarget) return refuse(`This shape layer must be rasterized before ${guard.text} (Layer > Rasterize Shape).`)
  if (guard.text && layer.kind === 'smart' && !guard.smartFilters && !doc.maskTarget) return askRasterizeSmart(layer, guard.text)
  if (guard.text && layer.kind === 'fill' && !doc.maskTarget) return refuse(`This fill layer must be rasterized before ${guard.text} (Layer > Rasterize Fill Content).`)
  if (guard.locks && lockRefusal(doc, layer.id, guard.locks.refuse)) return refuse(`Could not ${guard.locks.verb} because the layer is locked.`)
  return layer
}

function askRasterizeSmart(layer: LayerNode, before: string): null {
  const link = layer.smart?.file?.linked ? layer.smart.file.name || layer.smart.file.id : null
  store.set({ dialog: 'rasterizeSmart', rasterizePrompt: { layer: layer.id, name: layer.name, link, before } })
  return null
}

export interface StrokeCommit {
  readonly tool: 'brush' | 'pencil' | 'eraser' | 'clone' | 'heal' | 'spot_heal' | 'dodge' | 'burn' | 'sponge' | 'blur' | 'sharpen' | 'smudge' | 'history' | 'color_replace'
  readonly source?: { readonly dx: number; readonly dy: number }
  readonly finger?: boolean
  readonly type?: SpotHealType
  readonly source_step?: number
  readonly source_snapshot?: number
  readonly range?: 'shadows' | 'midtones' | 'highlights'
  readonly mode?: 'saturate' | 'desaturate' | ReplaceMode
  readonly sampling?: 'continuous' | 'once' | 'swatch'
  readonly sample?: readonly number[]
  readonly limits?: 'contiguous' | 'discontiguous'
  readonly tolerance?: number
  readonly color: Rgb
  readonly size: number
  readonly hardness: number
  readonly angle?: number
  readonly roundness?: number
  readonly opacity: number
  readonly flow: number
  readonly clip: Rect | null
  readonly dabs: readonly number[]
  readonly dab_shapes?: readonly number[]
  readonly dab_opacity?: readonly number[]
  readonly tip?: { readonly w: number; readonly h: number; readonly binary_index: number; readonly offset?: number }
  readonly noise?: boolean
  readonly wet_edges?: boolean
  readonly texture?: {
    readonly w: number
    readonly h: number
    readonly binary_index: number
    readonly offset: number
    readonly scale: number
    readonly depth: number
    readonly mode: 'multiply' | 'subtract'
  }
}

export function commitPatternStroke(doc: DocumentSession, layerId: string, stroke: Omit<StrokeCommit, 'tool'>): void {
  const pattern = store.state.patterns.find((p) => p.id === store.state.patternStamp.patternId) ?? store.state.patterns[0]
  if (!pattern) {
    notify('refusal', 'Define a pattern first (Edit > Define Pattern).')
    return
  }
  const args = { ...stroke, color: [...stroke.color], w: pattern.w, h: pattern.h, binary_index: 0, aligned: store.state.patternStamp.aligned }
  void guarded(() => doc.commit('Pattern Stamp', [op('stroke.pattern', layerId, args)], { bin: pattern.rgba }))
}

export function commitStroke(doc: DocumentSession, layerId: string, stroke: StrokeCommit, onMask: boolean, bin?: Uint8Array, title?: string): void {
  const labels = { eraser: 'Eraser', clone: 'Clone Stamp', heal: 'Healing Brush', spot_heal: 'Spot Healing Brush', dodge: 'Dodge Tool', burn: 'Burn Tool', sponge: 'Sponge Tool', blur: 'Blur Tool', sharpen: 'Sharpen Tool', smudge: 'Smudge Tool', history: 'History Brush', brush: 'Brush Tool', pencil: 'Pencil Tool', color_replace: 'Color Replacement Tool' } as const
  const label = title ?? labels[stroke.tool]
  if (doc.channelTarget) {
    const args = { ...stroke, color: [...stroke.color], ...channelArg(doc) }
    void commitLocal(doc, label, [op('stroke.apply', layerId, args)], QUICK_MASK_LAYER, true, bin)
    return
  }
  const args = { ...stroke, color: [...stroke.color], ...(onMask ? channelArg(doc) : {}) }
  if (doc.filterMaskTarget || stroke.tool === 'heal' || stroke.tool === 'spot_heal' || stroke.tool === 'smudge' || stroke.tool === 'pencil' || stroke.tool === 'color_replace') {
    void guarded(() => doc.commit(label, [op('stroke.apply', layerId, args)], bin ? { bin } : {}))
    return
  }
  void commitLocal(doc, label, [op('stroke.apply', layerId, args)], layerId, onMask, bin)
}
