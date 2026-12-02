import * as actions from '../../../actions/index.ts'
import { exportSvg, exportColorLookup, generateImageAssets, generatingFor, toggleGenerateAssets } from '../../../actions/index.ts'
import { deleteEmptyLayers, flattenAllLayerEffects, flattenAllMasks } from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function fileMenu({ hasDoc, s }: MenuContext): MenuEntry[] {
  return [
    { label: 'New…', keys: '⌘N', run: () => store.set({ dialog: 'new' }) },
    { label: 'Open…', keys: '⌘O', run: () => void actions.openImage() },
    'separator',
    { label: 'Close', keys: '⌘W', run: () => actions.closeDocument(), disabled: !hasDoc },
    { label: 'Close All', keys: '⌥⌘W', run: actions.closeAll, disabled: !hasDoc },
    { label: 'Save', keys: '⌘S', run: () => void actions.saveDocument(), disabled: !hasDoc },
    { label: 'Save As…', keys: '⇧⌘S', run: () => void actions.saveDocumentAs(), disabled: !hasDoc },
    { label: 'File Info…', keys: '⌥⇧⌘I', run: () => store.set({ dialog: 'fileInfo' }), disabled: !hasDoc },
    { label: 'Save a Copy…', keys: '⌥⌘S', run: () => store.set({ dialog: 'saveCopy' }), disabled: !hasDoc },
    { label: 'Revert', keys: 'F12', run: actions.revert, disabled: !hasDoc || !store.doc?.historyCursor },
    'separator',
    { label: 'Place Embedded…', run: () => void actions.placeImage(), disabled: !hasDoc },
    { label: 'Export As…', keys: '⌥⇧⌘W', run: () => store.set({ dialog: 'exportAs' }), disabled: !hasDoc },
    { label: 'Quick Export as PNG…', run: () => void actions.exportImage('png'), disabled: !hasDoc },
    { label: 'Export As JPEG…', run: () => void actions.exportImage('jpeg'), disabled: !hasDoc },
    { label: 'Save for Web (Legacy)…', keys: '⌥⇧⌘S', run: () => store.set({ dialog: 'saveForWeb' }), disabled: !hasDoc },
    { label: 'Data Sets as Files…', run: () => store.set({ dialog: 'variables' }), disabled: !hasDoc },
    {
      label: 'Generate',
      disabled: !hasDoc,
      items: [
        { label: 'Image Assets', check: generatingFor(s.activeDoc), run: () => void toggleGenerateAssets() },
        { label: 'Generate Image Assets Once…', run: () => void generateImageAssets() },
      ],
    },
    { label: 'Export as SVG…', run: () => void exportSvg(), disabled: !hasDoc },
    { label: 'Color Lookup Tables…', run: () => void exportColorLookup(), disabled: !hasDoc },
    { label: 'Export Layers to Files…', run: () => store.set({ dialog: 'exportLayers' }), disabled: !hasDoc },
    { label: 'Artboards to Files…', run: () => store.set({ dialog: 'exportArtboards' }), disabled: !hasDoc || actions.artboardCount(store.doc) === 0 },
    'separator',
    {
      label: 'Automate',
      items: [
        { label: 'Batch…', run: () => store.set({ dialog: 'batch' }) },
        { label: 'Conditional Mode Change…', run: () => store.set({ dialog: 'conditionalMode' }), disabled: !hasDoc },
        { label: 'Contact Sheet II…', run: () => store.set({ dialog: 'contactSheet' }) },
        { label: 'Photomerge…', run: () => store.set({ dialog: 'photomerge' }) },
        { label: 'Merge to HDR Pro…', run: () => store.set({ dialog: 'mergeHdr' }) },
        { label: 'Crop and Straighten Photos', run: () => void actions.cropAndStraighten(), disabled: !hasDoc },
        { label: 'Fit Image…', run: () => store.set({ dialog: 'fitImage' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Scripts',
      items: [
        { label: 'Image Processor…', run: () => store.set({ dialog: 'imageProcessor' }) },
        { label: 'Load Files into Stack…', run: () => store.set({ dialog: 'loadStack' }) },
        { label: 'Delete All Empty Layers', run: () => void deleteEmptyLayers(), disabled: !hasDoc },
        { label: 'Flatten All Layer Effects', run: () => void flattenAllLayerEffects(), disabled: !hasDoc },
        { label: 'Flatten All Masks', run: () => void flattenAllMasks(), disabled: !hasDoc },
        { label: 'Layer Comps to Files…', run: () => store.set({ dialog: 'compsToFiles' }), disabled: (store.doc?.snapshot.comps?.length ?? 0) === 0 },
        { label: 'Statistics…', run: () => store.set({ dialog: 'statistics' }), disabled: (store.doc?.selectedTop.length ?? 0) < 2 },
      ],
    },
  ]
}
