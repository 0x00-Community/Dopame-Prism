import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function selectMenu({ hasDoc, hasSelection, s }: MenuContext): MenuEntry[] {
  return [
    { label: 'All', keys: '⌘A', run: actions.selectAll, disabled: !hasDoc },
    { label: 'Deselect', keys: '⌘D', run: actions.deselect, disabled: !hasSelection },
    { label: 'Reselect', keys: '⇧⌘D', run: actions.reselect, disabled: !store.doc?.canReselect },
    { label: 'Inverse', keys: '⇧⌘I', run: actions.invertSelection, disabled: !hasSelection },
    'separator',
    { label: 'All Layers', keys: '⌥⌘A', run: actions.selectAllLayers, disabled: !hasDoc },
    { label: 'Similar Layers', run: actions.selectSimilarLayers, disabled: !hasDoc },
    { label: 'Find Layers', keys: '⌥⇧⌘F', run: actions.findLayers, disabled: !hasDoc },
    { label: 'Isolate Layers', check: s.layerFilter.on && s.layerFilter.mode === 'selected', run: actions.isolateLayers, disabled: !hasDoc },
    'separator',
    { label: 'Color Range…', run: () => store.set({ dialog: 'colorRange', colorSamples: [] }), disabled: !hasDoc },
    { label: 'Focus Area…', run: () => store.set({ dialog: 'focusArea' }), disabled: !hasDoc },
    { label: 'Subject', run: () => void actions.selectSubject(), disabled: !hasDoc },
    'separator',
    {
      label: 'Modify',
      disabled: !hasSelection,
      items: [
        ...(['border', 'smooth', 'expand', 'contract'] as const).map((kind) => ({
          label: `${kind[0]!.toUpperCase()}${kind.slice(1)}…`,
          run: () => store.set({ dialog: 'modifySelection', modifyKind: kind }),
          disabled: !hasSelection,
        })),
        { label: 'Feather…', keys: '⇧F6', run: () => store.set({ dialog: 'feather' }), disabled: !hasSelection },
      ],
    },
    { label: 'Grow', run: () => actions.growSelection(false), disabled: !hasSelection },
    { label: 'Similar', run: () => actions.growSelection(true), disabled: !hasSelection },
    { label: 'Transform Selection', run: actions.beginTransformSelection, disabled: !hasSelection || !!store.doc?.quickMask },
    'separator',
    { label: 'Select and Mask…', keys: '⌥⌘R', run: () => store.set({ dialog: 'selectAndMask' }), disabled: !hasSelection },
    'separator',
    { label: 'Edit in Quick Mask Mode', keys: 'Q', check: !!store.doc?.quickMask, run: actions.toggleQuickMask, disabled: !hasDoc },
    'separator',
    { label: 'Load Selection…', run: () => store.set({ dialog: 'loadSelection' }), disabled: !store.doc || store.doc.quickMask !== null || !store.doc.channels.some((c) => !c.quick_mask) },
    { label: 'Save Selection…', run: () => store.set({ dialog: 'saveSelection' }), disabled: !hasSelection || !!store.doc?.quickMask },
  ]
}
