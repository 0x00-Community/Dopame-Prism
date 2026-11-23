// Window > Actions (Photoshop's Actions panel): commands recorded with their settings,
// grouped into actions and sets, and played back on the active document. A command
// records itself where it commits (recordStep in core/actions.ts), after its checks
// passed, so a refused command leaves no step. Playback calls the same commands with
// recording off, one at a time: it waits until the step's commit has been applied and
// stops when a step changed nothing ("not available", as in Photoshop).
import * as actions from './actions.ts'
import { ADJUST_LABELS } from './adjustments.ts'
import { store } from './store.ts'
import type { MacroCommand, MacroSelection, MacroSet } from './types.ts'
import { newId, setReplaying, update, mapMacro, findMacro } from './macroStore.ts'

export { loadMacros, findMacro, recordStep } from './macroStore.ts'

export function select(selection: MacroSelection): void {
  store.set({ macroSelection: selection })
}

export function toggleExpanded(sel: MacroSelection): void {
  const sets = store.state.macros.map((s) => {
    if (s.id !== sel.set) return s
    if (!sel.macro) return { ...s, expanded: !s.expanded }
    return {
      ...s,
      macros: s.macros.map((m) => {
        if (m.id !== sel.macro) return m
        if (!sel.step) return { ...m, expanded: !m.expanded }
        return { ...m, steps: m.steps.map((st) => (st.id === sel.step ? { ...st, expanded: !st.expanded } : st)) }
      }),
    }
  })
  update(sets)
}

// The check column: a step on or off; for an action or a set, all its steps.
export function toggleEnabled(sel: MacroSelection): void {
  const sets = store.state.macros.map((s) => {
    if (s.id !== sel.set) return s
    const all = s.macros.flatMap((m) => (sel.macro && m.id !== sel.macro ? [] : m.steps))
    const on = !all.every((st) => st.enabled)
    return {
      ...s,
      macros: s.macros.map((m) => {
        if (sel.macro && m.id !== sel.macro) return m
        return { ...m, steps: m.steps.map((st) => (sel.step && st.id !== sel.step ? st : { ...st, enabled: sel.step ? !st.enabled : on })) }
      }),
    }
  })
  update(sets)
}

export function newSet(): void {
  const sets = store.state.macros
  const id = newId('set')
  update([...sets, { id, name: `Set ${sets.length + 1}`, expanded: true, macros: [] }], { set: id })
}

// New Action…: the action is added to the selected set (a new set when there is
// none) and recording starts at once, as in Photoshop.
export function newMacro(name: string): void {
  let sets = store.state.macros
  let setId = store.state.macroSelection?.set
  if (!setId || !sets.some((s) => s.id === setId)) {
    setId = sets[0]?.id ?? newId('set')
    if (sets.length === 0) sets = [{ id: setId, name: 'Set 1', expanded: true, macros: [] }]
  }
  const id = newId('a')
  const target = setId
  sets = sets.map((s) => (s.id === target ? { ...s, expanded: true, macros: [...s.macros, { id, name, expanded: true, steps: [] }] } : s))
  update(sets, { set: target, macro: id })
  store.set({ macroRecording: id, status: `Recording "${name}".` })
}

export function startRecording(): void {
  const found = findMacro(store.state.macroSelection)
  if (!found) {
    store.set({ dialog: 'newAction' })
    return
  }
  store.set({ macroRecording: found.macro.id, status: `Recording "${found.macro.name}".` })
}

export function stop(): void {
  if (store.state.macroRecording) store.set({ macroRecording: null, status: 'Recording stopped.' })
  if (store.state.macroPlaying) store.set({ macroPlaying: null })
}

export function deleteSelected(): void {
  const sel = store.state.macroSelection
  if (!sel || store.state.macroPlaying) return
  let sets: MacroSet[]
  if (!sel.macro) sets = store.state.macros.filter((s) => s.id !== sel.set)
  else if (!sel.step) sets = store.state.macros.map((s) => (s.id === sel.set ? { ...s, macros: s.macros.filter((m) => m.id !== sel.macro) } : s))
  else sets = mapMacro(sel.set, sel.macro, (m) => ({ ...m, steps: m.steps.filter((st) => st.id !== sel.step) }))
  if (sel.macro && store.state.macroRecording === sel.macro && !sel.step) store.set({ macroRecording: null })
  update(sets, sel.step ? { set: sel.set, macro: sel.macro } : sel.macro ? { set: sel.set } : null)
}

function run(cmd: MacroCommand): void | Promise<void> {
  switch (cmd.kind) {
    case 'filter':
      return actions.applyFilter(cmd.filter)
    case 'adjust':
      return actions.applyAdjust(cmd.adj)
    case 'autoAdjust':
      return actions.autoAdjust(cmd.mode)
    case 'adjustmentLayer':
      return actions.newAdjustmentLayer(cmd.adjKind)
    case 'imageSize':
      return actions.resizeImage(cmd.width, cmd.height, cmd.resample)
    case 'canvasSize':
      return actions.resizeCanvas(cmd.width, cmd.height, cmd.anchor)
    case 'rotate':
      return actions.rotateImage(cmd.rotation)
    case 'trim':
      return actions.trimImage(cmd.basis, cmd.sides)
    case 'cropToSelection':
      return actions.cropToSelection()
    case 'fill':
      return actions.fillWith(cmd.contents, cmd.opacity, cmd.patternId)
    case 'feather':
      return actions.featherSelection(cmd.radius)
    case 'select':
      return cmd.command === 'all' ? actions.selectAll() : cmd.command === 'deselect' ? actions.deselect() : actions.invertSelection()
    case 'layer': {
      const layer = { new: actions.newLayer, duplicate: actions.duplicateLayer, delete: () => actions.deleteLayer(), mergeDown: actions.mergeDown, mergeVisible: actions.mergeVisible, flatten: actions.flattenImage }
      return layer[cmd.command]()
    }
  }
}

// Play the selected action, or from the selected step to the end of its action.
export async function play(): Promise<void> {
  const sel = store.state.macroSelection
  const found = findMacro(sel)
  if (!found || store.state.macroPlaying || store.state.macroRecording) return
  const { set, macro } = found
  const start = sel?.step ? Math.max(0, macro.steps.findIndex((st) => st.id === sel.step)) : 0
  const steps = macro.steps.slice(start).filter((st) => st.enabled)
  if (!store.doc) {
    store.set({ status: `Could not play "${macro.name}" because there is no open document.` })
    return
  }
  store.set({ macroPlaying: macro.id, status: `Playing "${macro.name}"…` })
  setReplaying(true)
  let stopped: string | null = null
  try {
    for (const st of steps) {
      if (store.state.macroPlaying !== macro.id) {
        stopped = `Stopped "${macro.name}".`
        break
      }
      const doc = store.doc
      if (!doc) {
        stopped = `"${macro.name}" stopped: the document was closed.`
        break
      }
      store.set({ macroSelection: { set: set.id, macro: macro.id, step: st.id } })
      const before = doc.snapshot.revision
      await run(st.cmd)
      // Commands queue their commit synchronously or after a microtask; wait for it.
      await new Promise((r) => setTimeout(r, 0))
      await doc.idle()
      if (doc.snapshot.revision === before) {
        stopped = `"${macro.name}" stopped: the command "${st.label}" is not currently available.`
        break
      }
    }
  } finally {
    setReplaying(false)
    store.set({ macroPlaying: null, status: stopped ?? `Played "${macro.name}".` })
  }
}

const RESAMPLE: Record<string, string> = { bicubic: 'Bicubic', bilinear: 'Bilinear', nearest: 'Nearest Neighbor' }
const FILL: Record<string, string> = { fg: 'Foreground Color', bg: 'Background Color', black: 'Black', gray: '50% Gray', white: 'White', pattern: 'Pattern' }

function words(key: string): string {
  const s = key.replace(/_/g, ' ').replace(/([a-z])([A-Z])/g, '$1 $2').toLowerCase()
  return s.charAt(0).toUpperCase() + s.slice(1)
}

function shown(v: unknown): string {
  if (typeof v === 'number') return String(Math.round(v * 1000) / 1000)
  if (typeof v === 'boolean') return v ? 'On' : 'Off'
  if (Array.isArray(v)) return v.join(', ')
  return String(v)
}

// The settings shown under an expanded step, one "Name: value" per line.
export function stepDetails(cmd: MacroCommand): string[] {
  switch (cmd.kind) {
    case 'filter':
      return Object.entries(cmd.filter)
        .filter(([k, v]) => k !== 'kind' && k !== 'box' && k !== 'canvas' && v !== undefined)
        .map(([k, v]) => `${words(k)}: ${shown(v)}`)
    case 'adjust': {
      const lines = Object.entries(cmd.adj.params).map(([k, v]) => `${words(k)}: ${shown(v)}`)
      if (cmd.adj.points) lines.push(`Curve: ${cmd.adj.points.length} points`)
      else if (cmd.adj.lut) lines.push('Curve: custom')
      return lines
    }
    case 'autoAdjust':
      return []
    case 'adjustmentLayer':
      return [`Kind: ${ADJUST_LABELS[cmd.adjKind]}`]
    case 'imageSize':
      return [`Width: ${cmd.width} px`, `Height: ${cmd.height} px`, `Resample: ${RESAMPLE[cmd.resample]}`]
    case 'canvasSize':
      return [`Width: ${cmd.width} px`, `Height: ${cmd.height} px`, `Anchor: ${cmd.anchor[0]}, ${cmd.anchor[1]}`]
    case 'rotate':
      return []
    case 'trim': {
      const sides = Object.entries(cmd.sides)
        .filter(([, on]) => on)
        .map(([k]) => words(k))
      return [`Based On: ${cmd.basis === 'transparent' ? 'Transparent Pixels' : cmd.basis === 'topLeft' ? 'Top Left Pixel Color' : 'Bottom Right Pixel Color'}`, `Trim: ${sides.join(', ')}`]
    }
    case 'cropToSelection':
      return []
    case 'fill':
      return [`Using: ${FILL[cmd.contents]}`, `Opacity: ${Math.round(cmd.opacity * 100)}%`]
    case 'feather':
      return [`Radius: ${cmd.radius} px`]
    case 'select':
    case 'layer':
      return []
  }
}
