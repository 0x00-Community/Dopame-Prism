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
        ...allWorkspaces().map((w) => ({
          id: `window.workspace.apply.${w.name}`,
          label: w.name === ESSENTIALS ? 'Essentials (Default)' : w.name,
          check: s.workspace === w.name,
          run: () => applyWorkspace(w.name),
        })),
        'separator' as const,
        { id: 'window.workspace.reset', label: `Reset ${s.workspace}`, run: () => applyWorkspace(s.workspace) },
        { id: 'window.workspace.newWorkspace', label: 'New Workspace…', run: () => store.set({ dialog: 'newWorkspace' }) },
        {
          id: 'window.workspace.deleteWorkspace',
          label: 'Delete Workspace…',
          run: () => store.set({ dialog: 'deleteWorkspace' }),
          disabled: userWorkspaces().length === 0,
        },
        'separator' as const,
        { id: 'window.workspace.keyboardShortcutsAndMenus', label: 'Keyboard Shortcuts & Menus…', run: () => store.set({ dialog: 'keyboardShortcuts' }) },
      ],
    },
    {
      label: 'Arrange',
      disabled: s.docs.length < 2,
      items: [
        { id: 'window.arrange.consolidateAllToTabs', label: 'Consolidate All to Tabs', check: true, run: () => undefined },
        'separator' as const,
        { id: 'window.arrange.matchZoom', label: 'Match Zoom', run: () => actions.matchViews({ zoom: true }) },
        { id: 'window.arrange.matchLocation', label: 'Match Location', run: () => actions.matchViews({ location: true }) },
        { id: 'window.arrange.matchRotation', label: 'Match Rotation', run: () => actions.matchViews({ rotation: true }) },
        { id: 'window.arrange.matchAll', label: 'Match All', run: () => actions.matchViews({ zoom: true, location: true, rotation: true }) },
      ],
    },
    'separator',
    ...PANEL_ITEMS.map((p) => ({
      id: `window.${p.id}`,
      label: p.label,
      ...(p.keys ? { keys: p.keys } : {}),
      check: panelShown(s, p),
      run: () => store.set(togglePanel(s, p)),
    })),
  ]
}
