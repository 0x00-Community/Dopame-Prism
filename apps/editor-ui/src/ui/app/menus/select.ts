import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function selectMenu({ hasDoc, hasSelection, s }: MenuContext): MenuEntry[] {
  return [
    { id: 'select.all', label: 'All', keys: '⌘A', run: actions.selectAll, disabled: !hasDoc },
    { id: 'select.deselect', label: 'Deselect', keys: '⌘D', run: actions.deselect, disabled: !hasSelection },
    { id: 'select.reselect', label: 'Reselect', keys: '⇧⌘D', run: actions.reselect, disabled: !store.doc?.canReselect },
    { id: 'select.inverse', label: 'Inverse', keys: '⇧⌘I', run: actions.invertSelection, disabled: !hasSelection },
    'separator',
    { id: 'select.allLayers', label: 'All Layers', keys: '⌥⌘A', run: actions.selectAllLayers, disabled: !hasDoc },
    { id: 'select.similarLayers', label: 'Similar Layers', run: actions.selectSimilarLayers, disabled: !hasDoc },
    { id: 'select.findLayers', label: 'Find Layers', keys: '⌥⇧⌘F', run: actions.findLayers, disabled: !hasDoc },
    {
      id: 'select.isolateLayers',
      label: 'Isolate Layers',
      check: s.layerFilter.on && s.layerFilter.mode === 'selected',
      run: actions.isolateLayers,
      disabled: !hasDoc,
    },
    'separator',
    { id: 'select.colorRange', label: 'Color Range…', run: () => store.set({ dialog: 'colorRange', colorSamples: [] }), disabled: !hasDoc },
    { id: 'select.focusArea', label: 'Focus Area…', run: () => store.set({ dialog: 'focusArea' }), disabled: !hasDoc },
    { id: 'select.subject', label: 'Subject', run: () => void actions.selectSubject(), disabled: !hasDoc },
    'separator',
    {
      label: 'Modify',
      disabled: !hasSelection,
      items: [
        ...(['border', 'smooth', 'expand', 'contract'] as const).map((kind) => ({
          id: `select.modify.${kind}`,
          label: `${kind[0]!.toUpperCase()}${kind.slice(1)}…`,
          run: () => store.set({ dialog: 'modifySelection', modifyKind: kind }),
          disabled: !hasSelection,
        })),
        { id: 'select.modify.feather', label: 'Feather…', keys: '⇧F6', run: () => store.set({ dialog: 'feather' }), disabled: !hasSelection },
      ],
    },
    { id: 'select.grow', label: 'Grow', run: () => actions.growSelection(false), disabled: !hasSelection },
    { id: 'select.similar', label: 'Similar', run: () => actions.growSelection(true), disabled: !hasSelection },
    { id: 'select.transformSelection', label: 'Transform Selection', run: actions.beginTransformSelection, disabled: !hasSelection || !!store.doc?.quickMask },
    'separator',
    { id: 'select.selectAndMask', label: 'Select and Mask…', keys: '⌥⌘R', run: () => store.set({ dialog: 'selectAndMask' }), disabled: !hasSelection },
    'separator',
    {
      id: 'select.editInQuickMaskMode',
      label: 'Edit in Quick Mask Mode',
      keys: 'Q',
      check: !!store.doc?.quickMask,
      run: actions.toggleQuickMask,
      disabled: !hasDoc,
    },
    'separator',
    {
      id: 'select.loadSelection',
      label: 'Load Selection…',
      run: () => store.set({ dialog: 'loadSelection' }),
      disabled: !store.doc || store.doc.quickMask !== null || !store.doc.channels.some((c) => !c.quick_mask),
    },
    {
      id: 'select.saveSelection',
      label: 'Save Selection…',
      run: () => store.set({ dialog: 'saveSelection' }),
      disabled: !hasSelection || !!store.doc?.quickMask,
    },
  ]
}
