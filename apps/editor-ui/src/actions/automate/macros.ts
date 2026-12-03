import { applyAdjust, autoAdjust } from '../image/adjust.ts'
import { applyAdjustmentEdit, applyLayerStyle, deleteLayer, duplicateLayer, flattenImage, mergeDown, mergeVisible, newAdjustmentLayer } from '../layers/layers.ts'
import { newLayer, stampSelected, stampVisible } from '../layers/layers.ts'
import { applyFilter } from '../filters/filters.ts'
import { assignProfile, convertProfile } from '../document/profiles.ts'
import { cropToSelection, resizeCanvas, resizeImage, rotateImage, trimImage } from '../image/image.ts'
import { deselect, featherSelection, invertSelection, selectAll } from '../select/selection.ts'
import { fillWith } from '../paint/fill.ts'
import { transformActiveLayer } from '../transform/transform.ts'
import { ADJUST_LABELS } from '../../model/adjustments.ts'
import { galleryRows, isGalleryEffect } from '../../model/galleryArt.ts'
import { store } from '../../state/store.ts'
import { profileLabel } from '../../model/colorProfile.ts'
import type { Macro, MacroCommand, MacroSelection, MacroSet, MacroStep } from '../../model/types.ts'
import type { DocumentSession } from '../../session/session.ts'
import { newId, setReplaying, update, mapMacro, findMacro } from '../../state/presets/macroStore.ts'
import { notify } from '../../state/notify.ts'
import { setActiveDocument } from '../core/activeDocument.ts'
import { refuseInTransform, refuseInWorkspace } from '../core/modal.ts'

export { loadMacros, findMacro, recordStep } from '../../state/presets/macroStore.ts'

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

function run(cmd: MacroCommand, doc: DocumentSession): void | Promise<void> {
  switch (cmd.kind) {
    case 'filter':
      return applyFilter(cmd.filter, undefined, doc)
    case 'adjust':
      return applyAdjust(cmd.adj, doc)
    case 'autoAdjust':
      return autoAdjust(cmd.mode, doc)
    case 'adjustmentLayer':
      return newAdjustmentLayer(cmd.adjKind, doc)
    case 'imageSize':
      return resizeImage(cmd.width, cmd.height, cmd.resample, doc)
    case 'canvasSize':
      return resizeCanvas(cmd.width, cmd.height, cmd.anchor, doc)
    case 'rotate':
      return rotateImage(cmd.rotation, doc)
    case 'profile':
      return cmd.mode === 'assign' ? assignProfile(cmd.profile, doc) : convertProfile(cmd.profile, doc)
    case 'trim':
      return trimImage(cmd.basis, cmd.sides, doc)
    case 'cropToSelection':
      return cropToSelection(doc)
    case 'fill':
      return fillWith(cmd.contents, cmd.opacity, cmd.patternId, doc)
    case 'feather':
      return featherSelection(cmd.radius, doc)
    case 'select':
      return cmd.command === 'all' ? selectAll(doc) : cmd.command === 'deselect' ? deselect(doc) : invertSelection(doc)
    case 'transform':
      return transformActiveLayer(cmd.label, cmd.matrix, doc)
    case 'layerStyle':
      return applyLayerStyle(cmd.style, cmd.fill, cmd.opacity, cmd.blendIf ?? null, doc)
    case 'adjustmentEdit':
      return applyAdjustmentEdit(cmd.adj, doc)
    case 'layer': {
      const layer = {
        new: () => newLayer(doc),
        duplicate: () => duplicateLayer(doc),
        delete: () => deleteLayer(undefined, dialogFront(doc, !!doc.maskTarget && !!doc.activeLayer?.mask)),
        mergeDown: () => mergeDown(doc),
        mergeVisible: () => mergeVisible(doc),
        stampVisible: () => stampVisible(doc),
        stampSelected: () => stampSelected(doc),
        flatten: () => flattenImage(doc),
      }
      return layer[cmd.command]()
    }
  }
}

function dialogFront(doc: DocumentSession, dialog: boolean): DocumentSession {
  if (dialog && store.state.activeDoc !== doc.id) setActiveDocument(doc.id, () => ({}), { modals: 'end' })
  return doc
}

export async function play(): Promise<void> {
  const sel = store.state.macroSelection
  const found = findMacro(sel)
  if (!found || store.state.macroPlaying || store.state.macroRecording || refuseInWorkspace('play an action') || refuseInTransform('play an action')) return
  const { set, macro } = found
  const start = sel?.step ? Math.max(0, macro.steps.findIndex((st) => st.id === sel.step)) : 0
  const steps = macro.steps.slice(start).filter((st) => st.enabled)
  if (!store.doc) {
    notify('refusal', `Could not play "${macro.name}" because there is no open document.`)
    return
  }
  store.set({ macroPlaying: macro.id, status: `Playing "${macro.name}"…` })
  let stopped: string | null = null
  try {
    stopped = await playSteps(set, macro, steps)
  } finally {
    store.set({ macroPlaying: null, status: stopped ?? `Played "${macro.name}".` })
  }
}

export async function playSteps(set: MacroSet, macro: Macro, steps: readonly MacroStep[], target: DocumentSession | null = null): Promise<string | null> {
  setReplaying(true)
  try {
    for (const st of steps) {
      if (store.state.macroPlaying !== macro.id) return `Stopped "${macro.name}".`
      const doc = target ? (store.state.docs.includes(target) ? target : null) : store.doc
      if (!doc) return `"${macro.name}" stopped: the document was closed.`
      store.set({ macroSelection: { set: set.id, macro: macro.id, step: st.id } })
      const before = doc.snapshot.revision
      await run(st.cmd, doc)
      await new Promise((r) => setTimeout(r, 0))
      await doc.idle()
      if (doc.snapshot.revision === before) return `"${macro.name}" stopped: the command "${st.label}" is not currently available.`
    }
    return null
  } finally {
    setReplaying(false)
  }
}

const RESAMPLE: Record<string, string> = { bicubic: 'Bicubic', bilinear: 'Bilinear', nearest: 'Nearest Neighbor' }
const FILL: Record<string, string> = { fg: 'Foreground Color', bg: 'Background Color', black: 'Black', gray: '50% Gray', white: 'White', pattern: 'Pattern', content: 'Content-Aware' }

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

export function stepDetails(cmd: MacroCommand): string[] {
  switch (cmd.kind) {
    case 'filter': {
      const f = cmd.filter
      return Object.entries(f)
        .filter(([k, v]) => k !== 'kind' && k !== 'box' && k !== 'canvas' && v !== undefined)
        .flatMap(([k, v]) => (k === 'art' && isGalleryEffect(f.kind) ? galleryRows(f.kind, v).map((r) => `${r.label}: ${shown(r.value)}`) : [`${words(k)}: ${shown(v)}`]))
    }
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
    case 'profile':
      return [`Profile: ${profileLabel(cmd.profile)}`]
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
    case 'transform': {
      const m = cmd.matrix
      return m.length === 6 ? [`Matrix: ${m.map((v) => Math.round(v * 1000) / 1000).join(', ')}`] : ['Perspective / distort (9 numbers)']
    }
    case 'layerStyle':
      return [`Effects: ${cmd.style ? Object.entries(cmd.style).filter(([, v]) => typeof v === 'object' && v && (v as { enabled?: boolean }).enabled).map(([k]) => words(k)).join(', ') || 'none' : 'none'}`, `Fill: ${Math.round(cmd.fill * 100)}%`, `Opacity: ${Math.round(cmd.opacity * 100)}%`]
    case 'adjustmentEdit':
      return [`Kind: ${ADJUST_LABELS[cmd.adj.kind]}`, ...Object.entries(cmd.adj.params).map(([k, v]) => `${words(k)}: ${shown(v)}`)]
  }
}
