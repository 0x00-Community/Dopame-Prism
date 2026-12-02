import * as actions from '../../../actions/index.ts'
import { guidesFromShape, clearGuides } from '../../../actions/index.ts'
import { PROOF_LABELS, type ProofSetup } from '../../../model/colorProfile.ts'
import { store, type SnapTargets } from '../../../state/store.ts'
import { EXTRA_ITEMS, extraShown, setAllExtras, toggleExtra } from '../../../state/extras.ts'
import type { MenuContext, MenuEntry } from './types.ts'

const SNAP_ITEMS: readonly [keyof SnapTargets, string][] = [['guides', 'Guides'], ['grid', 'Grid'], ['layers', 'Layers'], ['bounds', 'Document Bounds']]

export function viewMenu({ hasDoc, s }: MenuContext): MenuEntry[] {
  return [
    { label: 'Zoom In', keys: '⌘+', run: () => actions.zoomAt(2), disabled: !hasDoc },
    { label: 'Zoom Out', keys: '⌘−', run: () => actions.zoomAt(0.5), disabled: !hasDoc },
    { label: 'Fit on Screen', keys: '⌘0', run: () => actions.fit(), disabled: !hasDoc },
    { label: '100%', keys: '⌘1', run: actions.actualPixels, disabled: !hasDoc },
    { label: '200%', run: () => actions.zoomTo(200), disabled: !hasDoc },
    'separator',
    { label: 'Flip Horizontal', check: !!store.doc?.view.flip, run: () => actions.flipView(), disabled: !hasDoc },
    'separator',
    {
      label: 'Proof Setup',
      items: [
        {
          label: s.cmykProof.custom ? `Custom: ${s.cmykProof.name}` : 'Working CMYK',
          check: s.proofSetup === 'cmyk',
          run: () => (s.cmykProof.custom ? store.set({ proofSetup: 'cmyk', proofColors: true }) : actions.chooseWorkingCmyk()),
        },
        { label: 'Custom…', run: () => store.set({ dialog: 'proofSetup' }) },
        'separator',
        ...(Object.keys(PROOF_LABELS) as ProofSetup[])
          .filter((id) => id !== 'cmyk')
          .map((id) => ({
            label: PROOF_LABELS[id],
            check: s.proofSetup === id,
            run: () => store.set({ proofSetup: id, proofColors: true }),
          })),
      ],
    },
    { label: 'Proof Colors', keys: '⌘Y', check: s.proofColors, run: () => store.set({ proofColors: !s.proofColors }), disabled: !hasDoc },
    { label: 'Gamut Warning', keys: '⇧⌘Y', check: s.gamutWarning, run: actions.toggleGamutWarning, disabled: !hasDoc },
    'separator',
    {
      label: 'Screen Mode',
      items: [
        { label: 'Standard Screen Mode', check: s.screenMode === 'standard', run: () => store.set({ screenMode: 'standard' }) },
        { label: 'Full Screen Mode With Menu Bar', check: s.screenMode === 'menuBar', run: () => store.set({ screenMode: 'menuBar' }) },
        { label: 'Full Screen Mode', check: s.screenMode === 'full', run: () => store.set({ screenMode: 'full' }) },
      ],
    },
    'separator',
    { label: 'Extras', keys: '⌘H', check: s.extras, run: () => store.set({ extras: !s.extras }) },
    {
      label: 'Show',
      items: [
        ...EXTRA_ITEMS.map((x) => ({ label: x.label, ...(x.keys ? { keys: x.keys } : {}), check: extraShown(s, x.key), run: () => store.set(toggleExtra(s, x.key)) })),
        'separator' as const,
        { label: 'All', run: () => store.set(setAllExtras(true)) },
        { label: 'None', run: () => store.set(setAllExtras(false)) },
      ],
    },
    'separator',
    { label: 'Rulers', keys: '⌘R', check: s.rulers, run: () => store.set({ rulers: !s.rulers }) },
    'separator',
    { label: 'Snap', keys: '⇧⌘;', check: s.snap, run: () => store.set({ snap: !s.snap }) },
    {
      label: 'Snap To',
      items: [
        ...SNAP_ITEMS.map(([key, label]) => ({ label, check: s.snapTo[key], run: () => store.set({ snapTo: { ...s.snapTo, [key]: !s.snapTo[key] } }) })),
        'separator' as const,
        { label: 'All', run: () => store.set({ snapTo: { guides: true, grid: true, layers: true, bounds: true } }) },
        { label: 'None', run: () => store.set({ snapTo: { guides: false, grid: false, layers: false, bounds: false } }) },
      ],
    },
    { label: 'Lock Guides', keys: '⌥⌘;', check: s.lockGuides, run: () => store.set({ lockGuides: !s.lockGuides }) },
    { label: 'Clear Guides', run: () => store.doc && clearGuides(store.doc), disabled: !hasDoc },
    { label: 'New Guide…', run: () => store.set({ dialog: 'newGuide' }), disabled: !hasDoc },
    { label: 'New Guide Layout…', run: () => store.set({ dialog: 'newGuideLayout' }), disabled: !hasDoc },
    { label: 'New Guides From Shape', run: () => store.doc && guidesFromShape(store.doc), disabled: !store.doc?.activeLayer },
    'separator',
    { label: 'Performance HUD', check: s.hud, run: () => store.set({ hud: !s.hud }) },
  ]
}
