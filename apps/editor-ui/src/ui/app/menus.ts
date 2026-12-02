import { comboMatches, needsModifier, parseKeys } from './shortcuts.ts'
import { VIEW_COMMANDS } from '../hooks/dialogNav.ts'
import { store } from '../../state/store.ts'
import { cachedCommands } from './commandCache.ts'
import { menuContext, type MenuEntry, type MenuItem } from './menus/types.ts'
import { fileMenu } from './menus/file.ts'
import { editMenu } from './menus/edit.ts'
import { imageMenu } from './menus/image.ts'
import { layerMenu } from './menus/layer.ts'
import { typeMenu } from './menus/type.ts'
import { selectMenu } from './menus/select.ts'
import { filterMenu } from './menus/filter.ts'
import { viewMenu } from './menus/view.ts'
import { windowMenu } from './menus/window.ts'
import { panelsMenu } from './menus/panels.ts'
import { helpMenu } from './menus/help.ts'

export type { MenuEntry, MenuItem }

export const PANEL_MENUS = 'Panel Menus'

export interface Command {
  readonly id: string
  readonly path: string
  readonly title: string
  readonly label: string
  readonly keys?: string
  readonly defaultKeys?: string
  readonly item: MenuItem
}

function overrideKeys(entries: readonly MenuEntry[], prefix: string, overrides: Readonly<Record<string, string>>): MenuEntry[] {
  return entries.map((e) => {
    if (e === 'separator') return e
    const path = `${prefix}>${e.label}`
    if (e.items) return { ...e, items: overrideKeys(e.items, path, overrides) }
    return path in overrides ? { ...e, keys: overrides[path] || undefined } : e
  })
}

export function menus(): Array<[string, MenuEntry[]]> {
  const overrides = store.state.shortcuts
  return baseMenus().map(([title, items]) => [title, overrideKeys(items, title, overrides)])
}

interface CommandTable {
  readonly list: Command[]
  readonly byId: ReadonlyMap<string, Command>
}

const table = (): CommandTable => cachedCommands(buildTable)

export const commands = (): Command[] => table().list

function commandById(id: string): Command | undefined {
  return table().byId.get(id)
}

function buildTable(): CommandTable {
  const out: Command[] = []
  const walk = (entries: readonly MenuEntry[], defaults: readonly MenuEntry[], title: string, prefix: string, trail: string) => {
    entries.forEach((e, i) => {
      const d = defaults[i]
      if (e === 'separator' || d === 'separator' || !d) return
      const path = `${prefix}>${e.label}`
      const label = trail ? `${trail} > ${e.label}` : e.label
      if (e.items && d.items) walk(e.items, d.items, title, path, label)
      else if (e.run) out.push({ id: e.id, path, title, label, keys: e.keys, defaultKeys: d.keys, item: e })
    })
  }
  const base = baseMenus()
  menus().forEach(([title, items], i) => walk(items, base[i]![1], title, title, ''))
  return { list: out, byId: new Map(out.map((c) => [c.id, c])) }
}

export function menuCommand(id: string): MenuItem | null {
  return commandById(id)?.item ?? null
}

export function menuShortcut(e: KeyboardEvent): MenuItem | null {
  for (const c of commands()) {
    if (!c.keys) continue
    const combo = parseKeys(c.keys)
    if (combo && !needsModifier(combo) && comboMatches(combo, e)) return c.item
  }
  return null
}

export function viewShortcut(e: KeyboardEvent): MenuItem | null {
  for (const c of commands()) {
    if (!c.keys || !VIEW_COMMANDS.includes(c.id)) continue
    const combo = parseKeys(c.keys)
    if (combo && comboMatches(combo, e)) return c.item
  }
  return null
}

function baseMenus(): Array<[string, MenuEntry[]]> {
  const c = menuContext()
  return [
    ['File', fileMenu(c)],
    ['Edit', editMenu(c)],
    ['Image', imageMenu(c)],
    ['Layer', layerMenu(c)],
    ['Type', typeMenu(c)],
    ['Select', selectMenu(c)],
    ['Filter', filterMenu(c)],
    ['View', viewMenu(c)],
    ['Window', windowMenu(c)],
    [PANEL_MENUS, panelsMenu(c)],
    ['Help', helpMenu(c)],
  ]
}
