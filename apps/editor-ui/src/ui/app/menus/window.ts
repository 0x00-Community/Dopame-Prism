import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { PANEL_ITEMS, panelShown, togglePanel } from '../panelCommands.ts'
import { allWorkspaces, applyWorkspace, ESSENTIALS, userWorkspaces } from '../../../state/presets/workspaces.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function windowMenu({ s }: MenuContext): MenuEntry[] {
  return [
    {
      label: 'Workspace',
      items: [
        ...allWorkspaces().map((w) => ({ label: w.name === ESSENTIALS ? 'Essentials (Default)' : w.name, check: s.workspace === w.name, run: () => applyWorkspace(w.name) })),
        'separator' as const,
        { label: `Reset ${s.workspace}`, run: () => applyWorkspace(s.workspace) },
        { label: 'New Workspace…', run: () => store.set({ dialog: 'newWorkspace' }) },
        { label: 'Delete Workspace…', run: () => store.set({ dialog: 'deleteWorkspace' }), disabled: userWorkspaces().length === 0 },
        'separator' as const,
        { label: 'Keyboard Shortcuts & Menus…', run: () => store.set({ dialog: 'keyboardShortcuts' }) },
      ],
    },
    {
      label: 'Arrange',
      disabled: s.docs.length < 2,
      items: [
        { label: 'Consolidate All to Tabs', check: true, run: () => undefined },
        'separator' as const,
        { label: 'Match Zoom', run: () => actions.matchViews({ zoom: true }) },
        { label: 'Match Location', run: () => actions.matchViews({ location: true }) },
        { label: 'Match Rotation', run: () => actions.matchViews({ rotation: true }) },
        { label: 'Match All', run: () => actions.matchViews({ zoom: true, location: true, rotation: true }) },
      ],
    },
    'separator',
    ...PANEL_ITEMS.map((p) => ({ label: p.label, ...(p.keys ? { keys: p.keys } : {}), check: panelShown(s, p), run: () => store.set(togglePanel(s, p)) })),
  ]
}
