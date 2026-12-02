import { LAYER_COLORS } from '../../model/types.ts'
import * as actions from '../../actions/index.ts'
import { store, useDoc } from '../../state/store.ts'
import { CONVERTIBLE } from '../../actions/index.ts'
import { PopupMenu, type MenuEntry } from '../widgets/popupMenu.tsx'
import type { MenuEntry as CommandEntry } from '../app/menus/types.ts'


export function LayerMenu({ id, x, y, close, rename }: { id: string; x: number; y: number; close: () => void; rename: (id: string) => void }) {
  const doc = useDoc()
  const layer = doc?.layers.find((l) => l.id === id)
  const index = doc?.layers.findIndex((l) => l.id === id) ?? 0
  const group = layer?.kind === 'group'
  const adjustment = layer?.kind === 'adjustment'
  const noun = group ? 'Group' : 'Layer'
  const items: MenuEntry[] = [
    { label: 'Blending Options…', run: () => actions.openLayerStyle('blending') },
    ...styleManagementItems().filter((e) => e !== 'separator' && e.label !== 'Scale Effects…' && e.label !== 'Global Light…' && !e.label.endsWith('All Effects')),
    'separator',
    { label: `Duplicate ${noun}…`, run: () => actions.duplicateLayer() },
    { label: `Delete ${noun}`, run: () => actions.deleteLayer(id), disabled: (doc?.layers.length ?? 0) <= 1 },
    'separator',
    { label: `Rename ${noun}…`, run: () => rename(id) },
    { label: layer?.visible ? `Hide ${noun}` : `Show ${noun}`, run: () => layer && actions.setVisibility(id, !layer.visible) },
    'separator',
    { label: 'Group from Layers…', run: () => actions.groupLayer() },
    ...(group ? [{ label: 'Ungroup Layers', run: () => actions.ungroupLayer() }] : []),
    'separator',
    group ? { label: 'Merge Group', run: () => actions.mergeDown() } : { label: 'Merge Down', run: () => actions.mergeDown(), disabled: index <= 0 || adjustment },
    { label: 'Select Pixels', run: () => actions.selectLayerPixels(id), disabled: !layer || group || adjustment || layer.bounds.w <= 0 },
    ...(layer?.kind === 'text'
      ? [
          { label: 'Create Work Path', run: () => actions.createWorkPathFromText(id) },
          { label: 'Convert to Shape', run: () => actions.convertTextToShape(id) },
          { label: 'Rasterize Type', run: () => actions.rasterizeType(id) },
        ]
      : []),
    ...(layer?.kind === 'shape' ? [{ label: 'Rasterize Shape', run: () => actions.rasterizeType(id) }] : []),
    ...(layer?.kind === 'fill' ? [{ label: 'Rasterize Fill Content', run: () => actions.rasterizeType(id) }] : []),
    ...(layer && CONVERTIBLE.has(layer.kind) ? [{ label: 'Convert to Smart Object', run: () => actions.convertToSmartObject(id) }] : []),
    ...(layer?.kind === 'smart' ? [{ label: 'Rasterize Smart Object', run: () => actions.rasterizeType(id) }] : []),
    'separator',
    layer?.mask
      ? { label: layer.mask.enabled ? 'Disable Layer Mask' : 'Enable Layer Mask', run: () => actions.enableMask(id, !layer.mask!.enabled) }
      : { label: 'Add Layer Mask', run: () => actions.addMask() },
    { label: 'Delete Layer Mask', run: () => actions.deleteMask(id), disabled: !layer?.mask },
    { label: 'Apply Layer Mask', run: () => actions.applyMask(id), disabled: !layer?.mask || group },
    'separator',
    ...LAYER_COLORS.map((c) => ({
      label: c.label,
      check: (layer?.color_label ?? 'none') === c.id,
      run: () => actions.setLayerColor(doc?.selectedIds.has(id) ? [...doc.selectedIds] : [id], c.id),
    })),
  ]
  return <PopupMenu items={items} x={x} y={y} close={close} />
}

export function MaskMenu({ id, x, y, close }: { id: string; x: number; y: number; close: () => void }) {
  const doc = useDoc()
  const layer = doc?.layers.find((l) => l.id === id)
  if (!layer?.mask) return null
  const hasSelection = !!doc?.selection
  const items: MenuEntry[] = [
    { label: layer.mask.enabled ? 'Disable Layer Mask' : 'Enable Layer Mask', run: () => actions.enableMask(id, !layer.mask!.enabled) },
    { label: 'Delete Layer Mask', run: () => actions.deleteMask(id) },
    { label: 'Apply Layer Mask', run: () => actions.applyMask(id), disabled: layer.kind === 'group' },
    'separator',
    { label: 'Add Mask To Selection', run: () => actions.selectionFromMask(id, 'add') },
    { label: 'Subtract Mask From Selection', run: () => actions.selectionFromMask(id, 'subtract'), disabled: !hasSelection },
    { label: 'Intersect Mask With Selection', run: () => actions.selectionFromMask(id, 'intersect'), disabled: !hasSelection },
    'separator',
    { label: 'Invert Mask', run: () => actions.invertMask(id) },
    {
      label: 'Select and Mask…',
      run: () => {
        actions.selectionFromMask(id, 'replace')
        store.set({ dialog: 'selectAndMask' })
      },
    },
  ]
  return <PopupMenu items={items} x={x} y={y} close={close} />
}

export function VectorMaskMenu({ id, x, y, close }: { id: string; x: number; y: number; close: () => void }) {
  const doc = useDoc()
  const layer = doc?.layers.find((l) => l.id === id)
  if (!layer?.vector_mask) return null
  const hasSelection = !!doc?.selection
  const path = actions.vectorMaskPathId(id)
  const items: MenuEntry[] = [
    { label: layer.vector_mask.enabled ? 'Disable Vector Mask' : 'Enable Vector Mask', run: () => actions.enableVectorMask(id, !layer.vector_mask!.enabled) },
    { label: 'Delete Vector Mask', run: () => actions.deleteVectorMask(id) },
    { label: 'Rasterize Vector Mask', run: () => actions.rasterizeVectorMask(id) },
    'separator',
    { label: 'Add Vector Mask To Selection', run: () => actions.selectionFromPath(path, 'add') },
    { label: 'Subtract Vector Mask From Selection', run: () => actions.selectionFromPath(path, 'subtract'), disabled: !hasSelection },
    { label: 'Intersect Vector Mask With Selection', run: () => actions.selectionFromPath(path, 'intersect'), disabled: !hasSelection },
  ]
  return <PopupMenu items={items} x={x} y={y} close={close} />
}

export function styleManagementItems(): CommandEntry[] {
  const doc = store.doc
  const styled = !!doc?.selectedTop.some((id) => doc.layers.find((n) => n.id === id)?.style)
  return [
    { id: 'layer.layerStyle.copyLayerStyle', label: 'Copy Layer Style', run: actions.copyLayerStyle, disabled: !doc?.activeLayer?.style },
    { id: 'layer.layerStyle.pasteLayerStyle', label: 'Paste Layer Style', run: actions.pasteLayerStyle, disabled: !doc || !actions.styleClipboardFull() },
    { id: 'layer.layerStyle.clearLayerStyle', label: 'Clear Layer Style', run: actions.clearLayerStyle, disabled: !styled },
    'separator',
    { id: 'layer.layerStyle.globalLight', label: 'Global Light…', run: () => store.set({ dialog: 'globalLight' }), disabled: !doc },
    {
      id: 'layer.layerStyle.createLayers',
      label: 'Create Layers',
      run: actions.createEffectLayers,
      disabled: !doc?.activeLayer?.style || !!doc.activeLayer.effects_hidden,
    },
    actions.anyEffectsShown()
      ? { id: 'layer.layerStyle.toggleAllEffects', label: 'Hide All Effects', run: () => actions.setAllEffectsVisible(false) }
      : {
        id: 'layer.layerStyle.toggleAllEffects',
        label: 'Show All Effects',
        run: () => actions.setAllEffectsVisible(true),
        disabled: !doc?.layers.some((n) => n.effects_hidden),
      },
    { id: 'layer.layerStyle.scaleEffects', label: 'Scale Effects…', run: () => store.set({ dialog: 'scaleEffects' }), disabled: !styled },
  ]
}
