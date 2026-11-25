import { store, type AppState } from '../store.ts'

type Panels = AppState['panels']

export interface Workspace {
  readonly name: string
  readonly panels: Panels
  readonly tabs: Readonly<Record<string, number>>
  readonly user?: boolean
}

const NONE: Panels = { color: false, properties: false, layers: false, history: false, navigator: false, info: false, histogram: false, type: false, brush: false, comps: false, notes: false, measure: false, toolPresets: false, cloneSource: false, gradients: false, patterns: false, shapes: false, glyphs: false, textStyles: false }

export const ESSENTIALS = 'Essentials'

export const BUILTIN_WORKSPACES: readonly Workspace[] = [
  { name: ESSENTIALS, panels: { ...NONE, color: true, properties: true, layers: true }, tabs: { color: 0, properties: 0, layers: 0 } },
  { name: 'Painting', panels: { ...NONE, color: true, layers: true, brush: true }, tabs: { color: 1, layers: 0, brushSettings: 1 } },
  { name: 'Photography', panels: { ...NONE, properties: true, layers: true, histogram: true }, tabs: { properties: 1, layers: 0 } },
  { name: 'Typography', panels: { ...NONE, properties: true, layers: true, type: true }, tabs: { properties: 0, layers: 0, type: 0 } },
]

const USER_KEY = 'dopame.workspaces'
const CURRENT_KEY = 'dopame.workspace'

function read<T>(key: string, fallback: T): T {
  try {
    const raw = globalThis.localStorage?.getItem(key)
    return raw ? (JSON.parse(raw) as T) : fallback
  } catch {
    return fallback
  }
}

function write(key: string, value: unknown): void {
  try {
    globalThis.localStorage?.setItem(key, JSON.stringify(value))
  } catch {
    return
  }
}

export function userWorkspaces(): Workspace[] {
  const list = read<unknown>(USER_KEY, [])
  if (!Array.isArray(list)) return []
  return list
    .filter((w): w is Workspace => !!w && typeof w === 'object' && typeof (w as Workspace).name === 'string' && typeof (w as Workspace).panels === 'object')
    .map((w) => ({ name: w.name, panels: { ...NONE, ...w.panels }, tabs: { ...(w.tabs ?? {}) }, user: true }))
}

export function allWorkspaces(): Workspace[] {
  return [...BUILTIN_WORKSPACES, ...userWorkspaces()]
}

export function applyWorkspace(name: string): void {
  const ws = allWorkspaces().find((w) => w.name === name) ?? BUILTIN_WORKSPACES[0]!
  write(CURRENT_KEY, ws.name)
  store.set((s) => ({ workspace: ws.name, panels: { ...ws.panels }, tabs: { ...s.tabs, ...ws.tabs }, panelsHidden: false }))
}

export function restoreWorkspace(): void {
  applyWorkspace(read<string>(CURRENT_KEY, ESSENTIALS))
}

export function saveWorkspace(name: string): void {
  const clean = name.trim()
  if (!clean || BUILTIN_WORKSPACES.some((w) => w.name === clean)) return
  const s = store.state
  const others = userWorkspaces().filter((w) => w.name !== clean)
  write(USER_KEY, [...others, { name: clean, panels: s.panels, tabs: s.tabs }])
  applyWorkspace(clean)
}

export function deleteWorkspace(name: string): void {
  write(USER_KEY, userWorkspaces().filter((w) => w.name !== name))
  if (store.state.workspace === name) applyWorkspace(ESSENTIALS)
  else store.set({})
}
