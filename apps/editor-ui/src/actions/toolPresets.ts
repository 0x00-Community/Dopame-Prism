import { setTool } from './text.ts'
import { store, TOOL_DEFAULTS, toolSettingKeys, type AppState, type ToolId, type ToolKey } from '../state/store.ts'
import type { Rgb } from '../model/types.ts'

export interface ToolPreset {
  readonly name: string
  readonly tool: ToolId
  readonly settings: Partial<Pick<AppState, ToolKey>>
  readonly color?: Rgb
  readonly user?: boolean
}

const KEY = 'dopame.toolPresets'

function brush(size: number, hardness: number, opacity: number, flow: number, airbrush = false): Partial<Pick<AppState, ToolKey>> {
  return { brush: { ...TOOL_DEFAULTS.brush, size, hardness, opacity, flow, angle: 0, roundness: 1, spacing: 0.25, airbrush } }
}

export function builtinToolPresets(): readonly ToolPreset[] {
  return [
    { name: 'Airbrush Soft Round 50 20% Flow', tool: 'brush', settings: brush(50, 0, 1, 0.2, true) },
    { name: 'Hard Round 9 px', tool: 'brush', settings: brush(9, 1, 1, 1) },
    { name: 'Pencil 1 px', tool: 'pencil', settings: brush(1, 1, 1, 1) },
    { name: 'Soft Eraser 100 px', tool: 'eraser', settings: { eraser: { ...TOOL_DEFAULTS.eraser, size: 100, hardness: 0, opacity: 1, flow: 1 }, eraserMode: 'brush' } },
    { name: 'Clone Stamp Soft 40 px', tool: 'cloneStamp', settings: brush(40, 0.3, 1, 1) },
    { name: 'Dodge Midtones 30%', tool: 'dodge', settings: { tone: { ...TOOL_DEFAULTS.tone, range: 'midtones', exposure: 0.3 } } },
    { name: 'Burn Shadows 20%', tool: 'burn', settings: { tone: { ...TOOL_DEFAULTS.tone, range: 'shadows', exposure: 0.2 } } },
    { name: 'Magic Wand Tolerance 10', tool: 'wand', settings: { wand: { ...TOOL_DEFAULTS.wand, tolerance: 10 } } },
    { name: 'Gradient Radial Black, White', tool: 'gradient', settings: { gradient: { ...TOOL_DEFAULTS.gradient, kind: 'radial' } } },
  ]
}

function readUser(): ToolPreset[] {
  try {
    const raw = globalThis.localStorage?.getItem(KEY)
    const list: unknown = raw ? JSON.parse(raw) : []
    if (!Array.isArray(list)) return []
    return list
      .filter((p): p is ToolPreset => !!p && typeof p === 'object' && typeof (p as ToolPreset).name === 'string' && typeof (p as ToolPreset).tool === 'string' && typeof (p as ToolPreset).settings === 'object')
      .map((p) => ({ ...p, user: true }))
  } catch {
    return []
  }
}

function writeUser(list: readonly ToolPreset[]): void {
  try {
    globalThis.localStorage?.setItem(KEY, JSON.stringify(list.map(({ user: _user, ...p }) => p)))
  } catch {
    return
  }
}

export function allToolPresets(): readonly ToolPreset[] {
  return [...builtinToolPresets(), ...readUser()]
}

export function createToolPreset(name: string, includeColor: boolean): ToolPreset {
  const s = store.state
  const settings = Object.fromEntries(toolSettingKeys(s.tool).map((k) => [k, s[k]])) as Partial<Pick<AppState, ToolKey>>
  const preset: ToolPreset = { name, tool: s.tool, settings, ...(includeColor ? { color: s.fg } : {}), user: true }
  writeUser([...readUser(), preset])
  store.set({ toolPresetsVersion: s.toolPresetsVersion + 1, activeToolPreset: name })
  return preset
}

export function deleteToolPreset(name: string): void {
  writeUser(readUser().filter((p) => p.name !== name))
  store.set((s) => ({ toolPresetsVersion: s.toolPresetsVersion + 1, activeToolPreset: s.activeToolPreset === name ? null : s.activeToolPreset }))
}

export function applyToolPreset(preset: ToolPreset): void {
  if (store.state.tool !== preset.tool) setTool(preset.tool)
  store.set({ ...preset.settings, ...(preset.color ? { fg: preset.color } : {}), activeToolPreset: preset.name })
}

export function uniquePresetName(base: string): string {
  const taken = new Set(allToolPresets().map((p) => p.name))
  if (!taken.has(base)) return base
  for (let i = 2; ; i++) if (!taken.has(`${base} ${i}`)) return `${base} ${i}`
}
