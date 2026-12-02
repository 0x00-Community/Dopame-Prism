import * as actions from '../../../actions/index.ts'
import { guidesFromShape, clearGuides } from '../../../actions/index.ts'
import { PROOF_LABELS, type ProofSetup } from '../../../model/colorProfile.ts'
import { store, type SnapTargets } from '../../../state/store.ts'
import { EXTRA_ITEMS, extraShown, setAllExtras, toggleExtra } from '../../../state/extras.ts'
import type { MenuContext, MenuEntry } from './types.ts'

const SNAP_ITEMS: readonly [keyof SnapTargets, string][] = [['guides', 'Guides'], ['grid', 'Grid'], ['layers', 'Layers'], ['bounds', 'Document Bounds']]

export function viewMenu({ hasDoc, s }: MenuContext): MenuEntry[] {
  return [
    { id: 'view.zoomIn', label: 'Zoom In', keys: '⌘+', run: () => actions.zoomAt(2), disabled: !hasDoc },
    { id: 'view.zoomOut', label: 'Zoom Out', keys: '⌘−', run: () => actions.zoomAt(0.5), disabled: !hasDoc },
    { id: 'view.fitOnScreen', label: 'Fit on Screen', keys: '⌘0', run: () => actions.fit(), disabled: !hasDoc },
    { id: 'view.100Percent', label: '100%', keys: '⌘1', run: actions.actualPixels, disabled: !hasDoc },
    { id: 'view.200Percent', label: '200%', run: () => actions.zoomTo(200), disabled: !hasDoc },
    'separator',
    { id: 'view.flipHorizontal', label: 'Flip Horizontal', check: !!store.doc?.view.flip, run: () => actions.flipView(), disabled: !hasDoc },
    'separator',
    {
      label: 'Proof Setup',
      items: [
        {
          id: 'view.proofSetup.workingCMYK',
          label: s.cmykProof.custom ? `Custom: ${s.cmykProof.name}` : 'Working CMYK',
          check: s.proofSetup === 'cmyk',
          run: () => (s.cmykProof.custom ? store.set({ proofSetup: 'cmyk', proofColors: true }) : actions.chooseWorkingCmyk()),
        },
        { id: 'view.proofSetup.custom', label: 'Custom…', run: () => store.set({ dialog: 'proofSetup' }) },
        'separator',
        ...(Object.keys(PROOF_LABELS) as ProofSetup[])
          .filter((id) => id !== 'cmyk')
          .map((id) => ({
            id: `view.proofSetup.${id}`,
            label: PROOF_LABELS[id],
            check: s.proofSetup === id,
            run: () => store.set({ proofSetup: id, proofColors: true }),
          })),
      ],
    },
    {
      id: 'view.proofColors',
      label: 'Proof Colors',
      keys: '⌘Y',
      check: s.proofColors,
      run: () => store.set({ proofColors: !s.proofColors }),
      disabled: !hasDoc,
    },
    { id: 'view.gamutWarning', label: 'Gamut Warning', keys: '⇧⌘Y', check: s.gamutWarning, run: actions.toggleGamutWarning, disabled: !hasDoc },
    'separator',
    {
      label: 'Screen Mode',
      items: [
        {
          id: 'view.screenMode.standardScreenMode',
          label: 'Standard Screen Mode',
          check: s.screenMode === 'standard',
          run: () => store.set({ screenMode: 'standard' }),
        },
        {
          id: 'view.screenMode.fullScreenModeWithMenuBar',
          label: 'Full Screen Mode With Menu Bar',
          check: s.screenMode === 'menuBar',
          run: () => store.set({ screenMode: 'menuBar' }),
        },
        { id: 'view.screenMode.fullScreenMode', label: 'Full Screen Mode', check: s.screenMode === 'full', run: () => store.set({ screenMode: 'full' }) },
      ],
    },
    'separator',
    { id: 'view.extras', label: 'Extras', keys: '⌘H', check: s.extras, run: () => store.set({ extras: !s.extras }) },
    {
      label: 'Show',
      items: [
        ...EXTRA_ITEMS.map((x) => ({
          id: `view.show.${x.key}`,
          label: x.label,
          ...(x.keys ? { keys: x.keys } : {}),
          check: extraShown(s, x.key),
          run: () => store.set(toggleExtra(s, x.key)),
        })),
        'separator' as const,
        { id: 'view.show.all', label: 'All', run: () => store.set(setAllExtras(true)) },
        { id: 'view.show.none', label: 'None', run: () => store.set(setAllExtras(false)) },
      ],
    },
    'separator',
    { id: 'view.rulers', label: 'Rulers', keys: '⌘R', check: s.rulers, run: () => store.set({ rulers: !s.rulers }) },
    'separator',
    { id: 'view.snap', label: 'Snap', keys: '⇧⌘;', check: s.snap, run: () => store.set({ snap: !s.snap }) },
    {
      label: 'Snap To',
      items: [
        ...SNAP_ITEMS.map(([key, label]) => ({
          id: `view.snapTo.${key}`,
          label,
          check: s.snapTo[key],
          run: () => store.set({ snapTo: { ...s.snapTo, [key]: !s.snapTo[key] } }),
        })),
        'separator' as const,
        { id: 'view.snapTo.all', label: 'All', run: () => store.set({ snapTo: { guides: true, grid: true, layers: true, bounds: true } }) },
        { id: 'view.snapTo.none', label: 'None', run: () => store.set({ snapTo: { guides: false, grid: false, layers: false, bounds: false } }) },
      ],
    },
    { id: 'view.lockGuides', label: 'Lock Guides', keys: '⌥⌘;', check: s.lockGuides, run: () => store.set({ lockGuides: !s.lockGuides }) },
    { id: 'view.clearGuides', label: 'Clear Guides', run: () => store.doc && clearGuides(store.doc), disabled: !hasDoc },
    { id: 'view.newGuide', label: 'New Guide…', run: () => store.set({ dialog: 'newGuide' }), disabled: !hasDoc },
    { id: 'view.newGuideLayout', label: 'New Guide Layout…', run: () => store.set({ dialog: 'newGuideLayout' }), disabled: !hasDoc },
    { id: 'view.newGuidesFromShape', label: 'New Guides From Shape', run: () => store.doc && guidesFromShape(store.doc), disabled: !store.doc?.activeLayer },
    'separator',
    { id: 'view.performanceHUD', label: 'Performance HUD', check: s.hud, run: () => store.set({ hud: !s.hud }) },
  ]
}
