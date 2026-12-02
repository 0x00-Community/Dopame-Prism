import { styleManagementItems } from '../../panels/layerMenus.tsx'
import * as actions from '../../../actions/index.ts'
import { copyCss, copySvg, CONVERTIBLE } from '../../../actions/index.ts'
import { ADJUST_LABELS, LAYER_ADJUSTMENTS } from '../../../model/adjustments.ts'
import { STYLE_PAGES } from '../../../model/styles.ts'
import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function layerMenu({
  hasDoc,
  hasSelection,
  activeMask,
  hasMask,
  maskEnabled,
  activeVector,
  hasVectorMask,
  vectorEnabled,
  hasRealPath,
}: MenuContext): MenuEntry[] {
  return [
    { label: 'New Layer', keys: '⇧⌘N', run: actions.newLayer, disabled: !hasDoc },
    { label: 'Duplicate Layer', run: actions.duplicateLayer, disabled: !hasDoc },
    { label: 'Delete Layer', run: () => actions.deleteLayer(), disabled: !hasDoc },
    { label: 'Delete Hidden Layers', run: actions.deleteHiddenLayers, disabled: !store.doc?.layers.some((n) => !n.visible) },
    'separator',
    { label: 'New Group', run: () => actions.groupLayer(true), disabled: !hasDoc },
    { label: 'Group Layers', keys: '⌘G', run: () => actions.groupLayer(), disabled: !hasDoc },
    { label: 'Ungroup Layers', keys: '⇧⌘G', run: actions.ungroupLayer, disabled: store.doc?.activeLayer?.kind !== 'group' },
    { label: store.doc?.activeLayer?.clipped ? 'Release Clipping Mask' : 'Create Clipping Mask', keys: '⌥⌘G', run: actions.toggleClippingMask, disabled: !hasDoc || store.doc?.activeLayer?.kind === 'group' },
    'separator',
    {
      label: 'Layer Style',
      disabled: !hasDoc,
      items: [
        ...STYLE_PAGES.map((p) => ({ label: `${p.label}…`, run: () => actions.openLayerStyle(p.id) })),
        'separator' as const,
        ...styleManagementItems(),
      ],
    },
    {
      label: 'New',
      disabled: !hasDoc,
      items: [
        { label: 'Layer…', keys: '⇧⌘N', run: actions.newLayer },
        { label: 'Layer via Copy', keys: '⌘J', run: () => actions.layerViaCopy(false) },
        { label: 'Layer via Cut', keys: '⇧⌘J', run: () => actions.layerViaCopy(true), disabled: !hasSelection },
        'separator',
        { label: 'Artboard…', run: () => store.set({ dialog: 'newArtboard' }) },
        { label: 'Artboard from Group', run: actions.artboardFromGroup, disabled: store.doc?.activeLayer?.kind !== 'group' || !!store.doc?.activeLayer?.parent_id || !!store.doc?.activeLayer?.artboard },
        { label: 'Artboard from Layers', run: actions.artboardFromLayers, disabled: !store.doc?.selectedTop.length },
      ],
    },
    {
      label: 'Arrange',
      disabled: !hasDoc,
      items: [
        { label: 'Bring to Front', keys: '⇧⌘]', run: () => actions.arrangeLayer('front') },
        { label: 'Bring Forward', keys: '⌘]', run: () => actions.arrangeLayer('forward') },
        { label: 'Send Backward', keys: '⌘[', run: () => actions.arrangeLayer('backward') },
        { label: 'Send to Back', keys: '⇧⌘[', run: () => actions.arrangeLayer('back') },
        'separator',
        { label: 'Reverse', run: actions.reverseLayers, disabled: (store.doc?.selectedTop.length ?? 0) < 2 },
      ],
    },
    {
      label: hasSelection ? 'Align Layers to Selection' : 'Align',
      disabled: !hasDoc,
      items: [
        { label: 'Top Edges', run: () => actions.alignLayers('top') },
        { label: 'Vertical Centers', run: () => actions.alignLayers('vcenter') },
        { label: 'Bottom Edges', run: () => actions.alignLayers('bottom') },
        'separator',
        { label: 'Left Edges', run: () => actions.alignLayers('left') },
        { label: 'Horizontal Centers', run: () => actions.alignLayers('hcenter') },
        { label: 'Right Edges', run: () => actions.alignLayers('right') },
      ],
    },
    {
      label: 'Distribute',
      disabled: (store.doc?.selectedTop.length ?? 0) < 3,
      items: [
        { label: 'Top Edges', run: () => actions.distributeLayers('top') },
        { label: 'Vertical Centers', run: () => actions.distributeLayers('vcenter') },
        { label: 'Bottom Edges', run: () => actions.distributeLayers('bottom') },
        'separator',
        { label: 'Left Edges', run: () => actions.distributeLayers('left') },
        { label: 'Horizontal Centers', run: () => actions.distributeLayers('hcenter') },
        { label: 'Right Edges', run: () => actions.distributeLayers('right') },
      ],
    },
    'separator',
    {
      label: 'New Fill Layer',
      disabled: !hasDoc,
      items: [
        { label: 'Solid Color…', run: () => actions.newFillLayer('solid') },
        { label: 'Gradient…', run: () => actions.newFillLayer('gradient') },
        { label: 'Pattern…', run: () => actions.newFillLayer('pattern'), disabled: !hasDoc },
      ],
    },
    {
      label: 'New Adjustment Layer',
      disabled: !hasDoc,
      items: LAYER_ADJUSTMENTS.map((kind) => ({ label: `${ADJUST_LABELS[kind]}…`, run: () => actions.newAdjustmentLayer(kind) })),
    },
    'separator',
    {
      label: (store.doc?.selectedTop.length ?? 0) > 1 ? 'Merge Layers' : store.doc?.activeLayer?.kind === 'group' ? 'Merge Group' : 'Merge Down',
      keys: '⌘E',
      run: actions.mergeDown,
      disabled: !hasDoc || ((store.doc?.selectedTop.length ?? 0) < 2 && store.doc?.activeLayer?.kind === 'adjustment'),
    },
    { label: 'Merge Visible', keys: '⇧⌘E', run: actions.mergeVisible, disabled: !hasDoc },
    { label: 'Hide Layers', keys: '⌘,', run: actions.hideLayers, disabled: !hasDoc },
    { label: 'Stamp Visible', keys: '⌥⇧⌘E', run: actions.stampVisible, disabled: !hasDoc },
    { label: 'Flatten Image', run: actions.flattenImage, disabled: !hasDoc },
    'separator',
    { label: 'Copy CSS', run: () => void copyCss(), disabled: !hasDoc },
    { label: 'Copy SVG', run: () => void copySvg(), disabled: !hasDoc },
    {
      label: store.doc?.activeLayer?.link && (store.doc?.selectedTop.length ?? 0) <= 1 ? 'Unlink Layers' : 'Link Layers',
      run: actions.linkLayers,
      disabled: !hasDoc || ((store.doc?.selectedTop.length ?? 0) < 2 && !store.doc?.activeLayer?.link),
    },
    { label: 'Select Linked Layers', run: actions.selectLinkedLayers, disabled: !store.doc?.activeLayer?.link },
    {
      label: 'Smart Objects',
      disabled: !hasDoc,
      items: [
        {
          label: 'Convert to Smart Object',
          run: () => actions.convertToSmartObject(),
          disabled: !CONVERTIBLE.has(store.doc?.activeLayer?.kind ?? ''),
        },
        { label: 'New Smart Object via Copy', run: actions.newSmartObjectViaCopy, disabled: store.doc?.activeLayer?.kind !== 'smart' },
        'separator',
        { label: 'Edit Contents', run: () => void actions.editSmartContents(), disabled: store.doc?.activeLayer?.kind !== 'smart' },
        { label: 'Reset Transform', run: actions.resetSmartTransform, disabled: store.doc?.activeLayer?.kind !== 'smart' },
        { label: 'Export Contents…', run: () => void actions.exportSmartContents(), disabled: store.doc?.activeLayer?.kind !== 'smart' },
        { label: 'Replace Contents…', run: () => void actions.replaceSmartContents(), disabled: store.doc?.activeLayer?.kind !== 'smart' },
      ],
    },
    {
      label:
        store.doc?.activeLayer?.kind === 'shape'
          ? 'Rasterize Shape'
          : store.doc?.activeLayer?.kind === 'fill'
            ? 'Rasterize Fill Content'
            : store.doc?.activeLayer?.kind === 'smart'
              ? 'Rasterize Smart Object'
              : 'Rasterize Type',
      run: () => actions.rasterizeType(),
      disabled: !['text', 'shape', 'fill', 'smart'].includes(store.doc?.activeLayer?.kind ?? ''),
    },
    'separator',
    {
      label: 'Layer Mask',
      disabled: !hasDoc,
      items: [
        { label: 'Reveal All', run: () => actions.addMask('reveal_all'), disabled: hasMask },
        { label: 'Hide All', run: () => actions.addMask('hide_all'), disabled: hasMask },
        { label: 'Reveal Selection', run: () => actions.addMask('selection'), disabled: hasMask || !hasSelection },
        { label: 'Hide Selection', run: () => actions.addMask('selection_inverse'), disabled: hasMask || !hasSelection },
        'separator',
        { label: 'Delete', run: () => actions.deleteMask(), disabled: !hasMask },
        { label: 'Apply', run: () => actions.applyMask(), disabled: !hasMask || store.doc?.activeLayer?.kind === 'group' },
        'separator',
        {
          label: maskEnabled === false ? 'Enable' : 'Disable',
          run: () => store.doc && actions.enableMask(store.doc.activeLayerId, maskEnabled === false),
          disabled: !hasMask,
        },
        {
          label: activeMask?.linked === false ? 'Link' : 'Unlink',
          run: () => store.doc && actions.linkMask(store.doc.activeLayerId, 'mask', activeMask?.linked === false),
          disabled: !hasMask,
        },
      ],
    },
    {
      label: 'Vector Mask',
      disabled: !hasDoc,
      items: [
        { label: 'Reveal All', run: () => actions.addVectorMask('reveal_all'), disabled: hasVectorMask },
        { label: 'Hide All', run: () => actions.addVectorMask('hide_all'), disabled: hasVectorMask },
        { label: 'Current Path', run: () => actions.addVectorMask('path'), disabled: hasVectorMask || !hasRealPath },
        'separator',
        { label: 'Delete', run: () => actions.deleteVectorMask(), disabled: !hasVectorMask },
        { label: 'Rasterize', run: () => actions.rasterizeVectorMask(), disabled: !hasVectorMask },
        'separator',
        {
          label: vectorEnabled === false ? 'Enable' : 'Disable',
          run: () => store.doc && actions.enableVectorMask(store.doc.activeLayerId, vectorEnabled === false),
          disabled: !hasVectorMask,
        },
        {
          label: activeVector?.linked === false ? 'Link' : 'Unlink',
          run: () => store.doc && actions.linkMask(store.doc.activeLayerId, 'vector_mask', activeVector?.linked === false),
          disabled: !hasVectorMask,
        },
      ],
    },
    {
      label: 'Matting',
      disabled: !hasDoc,
      items: [
        { label: 'Defringe…', run: () => store.set({ dialog: 'defringe' }) },
        { label: 'Remove Black Matte', run: () => actions.matting('remove_black') },
        { label: 'Remove White Matte', run: () => actions.matting('remove_white') },
      ],
    },
  ]
}
