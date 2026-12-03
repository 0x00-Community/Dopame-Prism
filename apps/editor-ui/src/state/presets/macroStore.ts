import { store } from '../store.ts'
import type { Macro, MacroCommand, MacroSelection, MacroSet, MacroStep } from '../../model/types.ts'
import { persisted } from '../../platform/storage.ts'
import { migrateGalleryFilter } from '../../model/galleryArt.ts'

const STORAGE_KEY = 'dopame-prism.actions.v1'
const LEGACY_KEY = 'dopame-ps.actions.v1'

let nextId = 1
export const newId = (prefix: string) => `${prefix}${Date.now().toString(36)}${(nextId++).toString(36)}`

let replaying = false

export function setReplaying(on: boolean): void {
  replaying = on
}

function step(label: string, cmd: MacroCommand): MacroStep {
  return { id: newId('s'), label, enabled: true, expanded: false, cmd }
}

function defaultSets(): MacroSet[] {
  return [
    {
      id: 'default',
      name: 'Default Actions',
      expanded: true,
      macros: [
        {
          id: 'sepia',
          name: 'Sepia Toning (layer)',
          expanded: false,
          steps: [
            step('Duplicate Layer', { kind: 'layer', command: 'duplicate' }),
            step('Desaturate', { kind: 'adjust', adj: { kind: 'desaturate', params: {} } }),
            step('Photo Filter', { kind: 'adjust', adj: { kind: 'photo_filter', params: { filter_r: 172, filter_g: 122, filter_b: 51, density: 60, preserve: 1 } } }),
          ],
        },
        {
          id: 'enhance',
          name: 'Quick Enhance',
          expanded: false,
          steps: [
            step('Auto Tone', { kind: 'autoAdjust', mode: 'tone' }),
            step('Unsharp Mask', { kind: 'filter', filter: { kind: 'unsharp_mask', radius: 1, amount: 0.5, threshold: 2 } }),
          ],
        },
      ],
    },
  ]
}

const macroSets = persisted<MacroSet[] | null, readonly MacroSet[]>(
  [STORAGE_KEY, LEGACY_KEY],
  (parsed) => (Array.isArray(parsed) ? (parsed as MacroSet[]) : null),
  () => null,
)

function migrateStep(step: MacroStep): MacroStep {
  return step.cmd?.kind === 'filter' ? { ...step, cmd: { ...step.cmd, filter: migrateGalleryFilter(step.cmd.filter) } } : step
}

function migrateMacros(sets: readonly MacroSet[]): MacroSet[] {
  return sets.map((s) => ({ ...s, macros: (s.macros ?? []).map((m) => ({ ...m, steps: (m.steps ?? []).map(migrateStep) })) }))
}

export function loadMacros(): void {
  const stored = macroSets.load()
  const sets = stored ? migrateMacros(stored) : null
  if (stored && JSON.stringify(sets) !== JSON.stringify(stored)) macroSets.save(sets!)
  store.set({ macros: sets ?? defaultSets() })
}

function save(sets: readonly MacroSet[]): void {
  macroSets.save(sets)
}

export function update(sets: readonly MacroSet[], selection?: MacroSelection | null): void {
  store.set(selection === undefined ? { macros: sets } : { macros: sets, macroSelection: selection })
  save(sets)
}

export function mapMacro(setId: string, macroId: string, f: (m: Macro) => Macro): MacroSet[] {
  return store.state.macros.map((s) => (s.id !== setId ? s : { ...s, macros: s.macros.map((m) => (m.id === macroId ? f(m) : m)) }))
}

export function findMacro(sel: MacroSelection | null): { set: MacroSet; macro: Macro } | null {
  if (!sel?.macro) return null
  const set = store.state.macros.find((s) => s.id === sel.set)
  const macro = set?.macros.find((m) => m.id === sel.macro)
  return set && macro ? { set, macro } : null
}

export function recordStep(label: string, cmd: MacroCommand): void {
  const id = store.state.macroRecording
  if (!id || replaying) return
  const set = store.state.macros.find((s) => s.macros.some((m) => m.id === id))
  if (!set) return
  update(mapMacro(set.id, id, (m) => ({ ...m, expanded: true, steps: [...m.steps, step(label, cmd)] })))
}
