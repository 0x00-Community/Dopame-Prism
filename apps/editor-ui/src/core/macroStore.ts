import { store } from './store.ts'
import type { Macro, MacroCommand, MacroSelection, MacroSet, MacroStep } from './types.ts'

const STORAGE_KEY = 'dopame-ps.actions.v1'

let nextId = 1
export const newId = (prefix: string) => `${prefix}${Date.now().toString(36)}${(nextId++).toString(36)}`

// True while playing, so the replayed commands do not record themselves again.
let replaying = false

export function setReplaying(on: boolean): void {
  replaying = on
}

export function isReplaying(): boolean {
  return replaying
}

function step(label: string, cmd: MacroCommand): MacroStep {
  return { id: newId('s'), label, enabled: true, expanded: false, cmd }
}

// Photoshop ships a Default Actions set; these two use only commands this editor records.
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

// Sets live in the page's localStorage (the first page setting that persists). A
// storage that throws or holds something unreadable falls back to the defaults.
export function loadMacros(): void {
  let sets: MacroSet[] | null = null
  try {
    const raw = globalThis.localStorage?.getItem(STORAGE_KEY)
    const parsed: unknown = raw ? JSON.parse(raw) : null
    if (Array.isArray(parsed)) sets = parsed as MacroSet[]
  } catch {
    sets = null
  }
  store.set({ macros: sets ?? defaultSets() })
}

function save(sets: readonly MacroSet[]): void {
  try {
    globalThis.localStorage?.setItem(STORAGE_KEY, JSON.stringify(sets))
  } catch {
    // Not persisted; the sets still work for this session.
  }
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

// Called by each recordable command in core/actions.ts once it is going to commit.
export function recordStep(label: string, cmd: MacroCommand): void {
  const id = store.state.macroRecording
  if (!id || replaying) return
  const set = store.state.macros.find((s) => s.macros.some((m) => m.id === id))
  if (!set) return
  update(mapMacro(set.id, id, (m) => ({ ...m, expanded: true, steps: [...m.steps, step(label, cmd)] })))
}
