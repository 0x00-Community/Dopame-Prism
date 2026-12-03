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
  s,
}: MenuContext): MenuEntry[] {
  const workspace = actions.workspaceOpen(s) !== null
  return [
    { id: 'layer.newLayer', label: 'New Layer', keys: '⇧⌘N', run: actions.newLayer, disabled: !hasDoc },
    { id: 'layer.duplicateLayer', label: 'Duplicate Layer', run: actions.duplicateLayer, disabled: !hasDoc },
    { id: 'layer.deleteLayer', label: 'Delete Layer', run: () => actions.deleteLayer(), disabled: !hasDoc },
    { id: 'layer.deleteHiddenLayers', label: 'Delete Hidden Layers', run: actions.deleteHiddenLayers, disabled: !store.doc?.layers.some((n) => !n.visible) },
    'separator',
    { id: 'layer.newGroup', label: 'New Group', run: () => actions.groupLayer(true), disabled: !hasDoc },
    { id: 'layer.groupLayers', label: 'Group Layers', keys: '⌘G', run: () => actions.groupLayer(), disabled: !hasDoc },
    { id: 'layer.ungroupLayers', label: 'Ungroup Layers', keys: '⇧⌘G', run: actions.ungroupLayer, disabled: store.doc?.activeLayer?.kind !== 'group' },
    {
      id: 'layer.createClippingMask',
      label: store.doc?.activeLayer?.clipped ? 'Release Clipping Mask' : 'Create Clipping Mask',
      keys: '⌥⌘G',
      run: actions.toggleClippingMask,
      disabled: !hasDoc || store.doc?.activeLayer?.kind === 'group',
    },
    'separator',
    {
      label: 'Layer Style',
      disabled: !hasDoc,
      items: [
        ...STYLE_PAGES.map((p) => ({ id: `layer.layerStyle.${p.id}`, label: `${p.label}…`, run: () => actions.openLayerStyle(p.id) })),
        'separator' as const,
        ...styleManagementItems(),
      ],
    },
    {
      label: 'New',
      disabled: !hasDoc,
      items: [
        { id: 'layer.new.layer', label: 'Layer…', keys: '⇧⌘N', run: actions.newLayer },
        { id: 'layer.new.layerViaCopy', label: 'Layer via Copy', keys: '⌘J', run: () => actions.layerViaCopy(false) },
        { id: 'layer.new.layerViaCut', label: 'Layer via Cut', keys: '⇧⌘J', run: () => actions.layerViaCopy(true), disabled: !hasSelection },
        'separator',
        { id: 'layer.new.artboard', label: 'Artboard…', run: () => store.set({ dialog: 'newArtboard' }) },
        {
          id: 'layer.new.artboardFromGroup',
          label: 'Artboard from Group',
          run: actions.artboardFromGroup,
          disabled: store.doc?.activeLayer?.kind !== 'group' || !!store.doc?.activeLayer?.parent_id || !!store.doc?.activeLayer?.artboard,
        },
        { id: 'layer.new.artboardFromLayers', label: 'Artboard from Layers', run: actions.artboardFromLayers, disabled: !store.doc?.selectedTop.length },
      ],
    },
    {
      label: 'Arrange',
      disabled: !hasDoc,
      items: [
        { id: 'layer.arrange.bringToFront', label: 'Bring to Front', keys: '⇧⌘]', run: () => actions.arrangeLayer('front') },
        { id: 'layer.arrange.bringForward', label: 'Bring Forward', keys: '⌘]', run: () => actions.arrangeLayer('forward') },
        { id: 'layer.arrange.sendBackward', label: 'Send Backward', keys: '⌘[', run: () => actions.arrangeLayer('backward') },
        { id: 'layer.arrange.sendToBack', label: 'Send to Back', keys: '⇧⌘[', run: () => actions.arrangeLayer('back') },
        'separator',
        { id: 'layer.arrange.reverse', label: 'Reverse', run: actions.reverseLayers, disabled: (store.doc?.selectedTop.length ?? 0) < 2 },
      ],
    },
    {
      label: hasSelection ? 'Align Layers to Selection' : 'Align',
      disabled: !hasDoc,
      items: [
        { id: 'layer.align.topEdges', label: 'Top Edges', run: () => actions.alignLayers('top') },
        { id: 'layer.align.verticalCenters', label: 'Vertical Centers', run: () => actions.alignLayers('vcenter') },
        { id: 'layer.align.bottomEdges', label: 'Bottom Edges', run: () => actions.alignLayers('bottom') },
        'separator',
        { id: 'layer.align.leftEdges', label: 'Left Edges', run: () => actions.alignLayers('left') },
        { id: 'layer.align.horizontalCenters', label: 'Horizontal Centers', run: () => actions.alignLayers('hcenter') },
        { id: 'layer.align.rightEdges', label: 'Right Edges', run: () => actions.alignLayers('right') },
      ],
    },
    {
      label: 'Distribute',
      disabled: (store.doc?.selectedTop.length ?? 0) < 3,
      items: [
        { id: 'layer.distribute.topEdges', label: 'Top Edges', run: () => actions.distributeLayers('top') },
        { id: 'layer.distribute.verticalCenters', label: 'Vertical Centers', run: () => actions.distributeLayers('vcenter') },
        { id: 'layer.distribute.bottomEdges', label: 'Bottom Edges', run: () => actions.distributeLayers('bottom') },
        'separator',
        { id: 'layer.distribute.leftEdges', label: 'Left Edges', run: () => actions.distributeLayers('left') },
        { id: 'layer.distribute.horizontalCenters', label: 'Horizontal Centers', run: () => actions.distributeLayers('hcenter') },
        { id: 'layer.distribute.rightEdges', label: 'Right Edges', run: () => actions.distributeLayers('right') },
      ],
    },
    'separator',
    {
      label: 'New Fill Layer',
      disabled: !hasDoc,
      items: [
        { id: 'layer.newFillLayer.solidColor', label: 'Solid Color…', run: () => actions.newFillLayer('solid') },
        { id: 'layer.newFillLayer.gradient', label: 'Gradient…', run: () => actions.newFillLayer('gradient') },
        { id: 'layer.newFillLayer.pattern', label: 'Pattern…', run: () => actions.newFillLayer('pattern'), disabled: !hasDoc },
      ],
    },
    {
      label: 'New Adjustment Layer',
      disabled: !hasDoc,
      items: LAYER_ADJUSTMENTS.map((kind) => ({
        id: `layer.newAdjustmentLayer.${kind}`,
        label: `${ADJUST_LABELS[kind]}…`,
        run: () => actions.newAdjustmentLayer(kind),
      })),
    },
    'separator',
    {
      id: 'layer.mergeDown',
      label: (store.doc?.selectedTop.length ?? 0) > 1 ? 'Merge Layers' : store.doc?.activeLayer?.kind === 'group' ? 'Merge Group' : 'Merge Down',
      keys: '⌘E',
      run: actions.mergeDown,
      disabled: !hasDoc || ((store.doc?.selectedTop.length ?? 0) < 2 && store.doc?.activeLayer?.kind === 'adjustment'),
    },
    { id: 'layer.mergeVisible', label: 'Merge Visible', keys: '⇧⌘E', run: actions.mergeVisible, disabled: !hasDoc },
    { id: 'layer.hideLayers', label: 'Hide Layers', keys: '⌘,', run: actions.hideLayers, disabled: !hasDoc },
    { id: 'layer.stampVisible', label: 'Stamp Visible', keys: '⌥⇧⌘E', run: actions.stampVisible, disabled: !hasDoc },
    { id: 'layer.flattenImage', label: 'Flatten Image', run: actions.flattenImage, disabled: !hasDoc },
    'separator',
    { id: 'layer.copyCSS', label: 'Copy CSS', run: () => void copyCss(), disabled: !hasDoc },
    { id: 'layer.copySVG', label: 'Copy SVG', run: () => void copySvg(), disabled: !hasDoc },
    {
      id: 'layer.linkLayers',
      label: store.doc?.activeLayer?.link && (store.doc?.selectedTop.length ?? 0) <= 1 ? 'Unlink Layers' : 'Link Layers',
      run: actions.linkLayers,
      disabled: !hasDoc || ((store.doc?.selectedTop.length ?? 0) < 2 && !store.doc?.activeLayer?.link),
    },
    { id: 'layer.selectLinkedLayers', label: 'Select Linked Layers', run: actions.selectLinkedLayers, disabled: !store.doc?.activeLayer?.link },
    {
      label: 'Smart Objects',
      disabled: !hasDoc,
      items: [
        {
          id: 'layer.smartObjects.convertToSmartObject',
          label: 'Convert to Smart Object',
          run: () => actions.convertToSmartObject(),
          disabled: !CONVERTIBLE.has(store.doc?.activeLayer?.kind ?? ''),
        },
        {
          id: 'layer.smartObjects.newSmartObjectViaCopy',
          label: 'New Smart Object via Copy',
          run: actions.newSmartObjectViaCopy,
          disabled: store.doc?.activeLayer?.kind !== 'smart',
        },
        'separator',
        {
          id: 'layer.smartObjects.editContents',
          label: 'Edit Contents',
          run: () => void actions.editSmartContents(),
          disabled: store.doc?.activeLayer?.kind !== 'smart' || workspace,
        },
        {
          id: 'layer.smartObjects.resetTransform',
          label: 'Reset Transform',
          run: actions.resetSmartTransform,
          disabled: store.doc?.activeLayer?.kind !== 'smart',
        },
        {
          id: 'layer.smartObjects.exportContents',
          label: 'Export Contents…',
          run: () => void actions.exportSmartContents(),
          disabled: store.doc?.activeLayer?.kind !== 'smart',
        },
        {
          id: 'layer.smartObjects.replaceContents',
          label: 'Replace Contents…',
          run: () => void actions.replaceSmartContents(),
          disabled: store.doc?.activeLayer?.kind !== 'smart',
        },
      ],
    },
    {
      id: 'layer.rasterize',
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
        { id: 'layer.layerMask.revealAll', label: 'Reveal All', run: () => actions.addMask('reveal_all'), disabled: hasMask },
        { id: 'layer.layerMask.hideAll', label: 'Hide All', run: () => actions.addMask('hide_all'), disabled: hasMask },
        { id: 'layer.layerMask.revealSelection', label: 'Reveal Selection', run: () => actions.addMask('selection'), disabled: hasMask || !hasSelection },
        { id: 'layer.layerMask.hideSelection', label: 'Hide Selection', run: () => actions.addMask('selection_inverse'), disabled: hasMask || !hasSelection },
        'separator',
        { id: 'layer.layerMask.delete', label: 'Delete', run: () => actions.deleteMask(), disabled: !hasMask },
        { id: 'layer.layerMask.apply', label: 'Apply', run: () => actions.applyMask(), disabled: !hasMask || store.doc?.activeLayer?.kind === 'group' },
        'separator',
        {
          id: 'layer.layerMask.toggleEnabled',
          label: maskEnabled === false ? 'Enable' : 'Disable',
          run: () => store.doc && actions.enableMask(store.doc.activeLayerId, maskEnabled === false),
          disabled: !hasMask,
        },
        {
          id: 'layer.layerMask.toggleLink',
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
        { id: 'layer.vectorMask.revealAll', label: 'Reveal All', run: () => actions.addVectorMask('reveal_all'), disabled: hasVectorMask },
        { id: 'layer.vectorMask.hideAll', label: 'Hide All', run: () => actions.addVectorMask('hide_all'), disabled: hasVectorMask },
        { id: 'layer.vectorMask.currentPath', label: 'Current Path', run: () => actions.addVectorMask('path'), disabled: hasVectorMask || !hasRealPath },
        'separator',
        { id: 'layer.vectorMask.delete', label: 'Delete', run: () => actions.deleteVectorMask(), disabled: !hasVectorMask },
        { id: 'layer.vectorMask.rasterize', label: 'Rasterize', run: () => actions.rasterizeVectorMask(), disabled: !hasVectorMask },
        'separator',
        {
          id: 'layer.vectorMask.toggleEnabled',
          label: vectorEnabled === false ? 'Enable' : 'Disable',
          run: () => store.doc && actions.enableVectorMask(store.doc.activeLayerId, vectorEnabled === false),
          disabled: !hasVectorMask,
        },
        {
          id: 'layer.vectorMask.toggleLink',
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
        { id: 'layer.matting.defringe', label: 'Defringe…', run: () => store.set({ dialog: 'defringe' }) },
        { id: 'layer.matting.removeBlackMatte', label: 'Remove Black Matte', run: () => actions.matting('remove_black') },
        { id: 'layer.matting.removeWhiteMatte', label: 'Remove White Matte', run: () => actions.matting('remove_white') },
      ],
    },
  ]
}
