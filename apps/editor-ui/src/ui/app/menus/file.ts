import * as actions from '../../../actions/index.ts'
import { exportSvg, exportColorLookup, generateImageAssets, generatingFor, toggleGenerateAssets } from '../../../actions/index.ts'
import { deleteEmptyLayers, flattenAllLayerEffects, flattenAllMasks } from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function fileMenu({ hasDoc, s }: MenuContext): MenuEntry[] {
  const workspace = actions.workspaceOpen(s) !== null
  return [
    { id: 'file.new', label: 'New…', keys: '⌘N', run: () => store.set({ dialog: 'new' }), disabled: workspace },
    { id: 'file.open', label: 'Open…', keys: '⌘O', run: () => void actions.openImage(), disabled: workspace },
    'separator',
    { id: 'file.close', label: 'Close', keys: '⌘W', run: () => actions.closeDocument(), disabled: !hasDoc || workspace },
    { id: 'file.closeAll', label: 'Close All', keys: '⌥⌘W', run: actions.closeAll, disabled: !hasDoc || workspace },
    { id: 'file.save', label: 'Save', keys: '⌘S', run: () => void actions.saveDocument(), disabled: !hasDoc },
    { id: 'file.saveAs', label: 'Save As…', keys: '⇧⌘S', run: () => void actions.saveDocumentAs(), disabled: !hasDoc },
    { id: 'file.fileInfo', label: 'File Info…', keys: '⌥⇧⌘I', run: () => store.set({ dialog: 'fileInfo' }), disabled: !hasDoc },
    { id: 'file.saveACopy', label: 'Save a Copy…', keys: '⌥⌘S', run: () => store.set({ dialog: 'saveCopy' }), disabled: !hasDoc },
    { id: 'file.revert', label: 'Revert', keys: 'F12', run: actions.revert, disabled: !hasDoc || !store.doc?.historyCursor },
    'separator',
    { id: 'file.placeEmbedded', label: 'Place Embedded…', run: () => void actions.placeImage(), disabled: !hasDoc },
    { id: 'file.exportAs', label: 'Export As…', keys: '⌥⇧⌘W', run: () => store.set({ dialog: 'exportAs' }), disabled: !hasDoc },
    { id: 'file.quickExportAsPNG', label: 'Quick Export as PNG…', run: () => void actions.exportImage('png'), disabled: !hasDoc },
    { id: 'file.exportAsJPEG', label: 'Export As JPEG…', run: () => void actions.exportImage('jpeg'), disabled: !hasDoc },
    { id: 'file.saveForWebLegacy', label: 'Save for Web (Legacy)…', keys: '⌥⇧⌘S', run: () => store.set({ dialog: 'saveForWeb' }), disabled: !hasDoc },
    { id: 'file.dataSetsAsFiles', label: 'Data Sets as Files…', run: () => store.set({ dialog: 'variables' }), disabled: !hasDoc },
    {
      label: 'Generate',
      disabled: !hasDoc,
      items: [
        { id: 'file.generate.imageAssets', label: 'Image Assets', check: generatingFor(s.activeDoc), run: () => void toggleGenerateAssets() },
        { id: 'file.generate.generateImageAssetsOnce', label: 'Generate Image Assets Once…', run: () => void generateImageAssets() },
      ],
    },
    { id: 'file.exportAsSVG', label: 'Export as SVG…', run: () => void exportSvg(), disabled: !hasDoc },
    { id: 'file.colorLookupTables', label: 'Color Lookup Tables…', run: () => void exportColorLookup(), disabled: !hasDoc },
    { id: 'file.exportLayersToFiles', label: 'Export Layers to Files…', run: () => store.set({ dialog: 'exportLayers' }), disabled: !hasDoc },
    {
      id: 'file.artboardsToFiles',
      label: 'Artboards to Files…',
      run: () => store.set({ dialog: 'exportArtboards' }),
      disabled: !hasDoc || actions.artboardCount(store.doc) === 0,
    },
    'separator',
    {
      label: 'Automate',
      items: [
        { id: 'file.automate.batch', label: 'Batch…', run: () => store.set({ dialog: 'batch' }), disabled: workspace },
        {
          id: 'file.automate.conditionalModeChange',
          label: 'Conditional Mode Change…',
          run: () => store.set({ dialog: 'conditionalMode' }),
          disabled: !hasDoc,
        },
        { id: 'file.automate.contactSheetII', label: 'Contact Sheet II…', run: () => store.set({ dialog: 'contactSheet' }), disabled: workspace },
        { id: 'file.automate.photomerge', label: 'Photomerge…', run: () => store.set({ dialog: 'photomerge' }), disabled: workspace },
        { id: 'file.automate.mergeToHDRPro', label: 'Merge to HDR Pro…', run: () => store.set({ dialog: 'mergeHdr' }), disabled: workspace },
        { id: 'file.automate.cropAndStraightenPhotos', label: 'Crop and Straighten Photos', run: () => void actions.cropAndStraighten(), disabled: !hasDoc || workspace },
        { id: 'file.automate.fitImage', label: 'Fit Image…', run: () => store.set({ dialog: 'fitImage' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Scripts',
      items: [
        { id: 'file.scripts.imageProcessor', label: 'Image Processor…', run: () => store.set({ dialog: 'imageProcessor' }) },
        { id: 'file.scripts.loadFilesIntoStack', label: 'Load Files into Stack…', run: () => store.set({ dialog: 'loadStack' }), disabled: workspace },
        { id: 'file.scripts.deleteAllEmptyLayers', label: 'Delete All Empty Layers', run: () => void deleteEmptyLayers(), disabled: !hasDoc },
        { id: 'file.scripts.flattenAllLayerEffects', label: 'Flatten All Layer Effects', run: () => void flattenAllLayerEffects(), disabled: !hasDoc },
        { id: 'file.scripts.flattenAllMasks', label: 'Flatten All Masks', run: () => void flattenAllMasks(), disabled: !hasDoc },
        {
          id: 'file.scripts.layerCompsToFiles',
          label: 'Layer Comps to Files…',
          run: () => store.set({ dialog: 'compsToFiles' }),
          disabled: (store.doc?.snapshot.comps?.length ?? 0) === 0,
        },
        {
          id: 'file.scripts.statistics',
          label: 'Statistics…',
          run: () => store.set({ dialog: 'statistics' }),
          disabled: (store.doc?.selectedTop.length ?? 0) < 2,
        },
      ],
    },
  ]
}
