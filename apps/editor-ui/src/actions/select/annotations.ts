import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { CountGroup, DocNote } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'

const NOTE_YELLOW: readonly [number, number, number] = [255, 214, 10]
const COUNT_COLORS: readonly (readonly [number, number, number])[] = [
  [230, 40, 40],
  [40, 120, 230],
  [30, 170, 80],
  [230, 140, 20],
]

export function notesOf(): readonly DocNote[] {
  return store.doc?.snapshot.annotations?.notes ?? []
}

export function countsOf(): readonly CountGroup[] {
  return store.doc?.snapshot.annotations?.counts ?? []
}

let queue: Promise<unknown> = Promise.resolve()

function mutate(label: string, change: () => { notes?: readonly DocNote[]; counts?: readonly CountGroup[] } | null): void {
  const doc = store.doc
  if (!doc) return
  queue = queue.then(() => {
    if (store.doc !== doc) return
    const next = change()
    if (!next) return
    return guarded(() => doc.commit(label, [op('annotations.set', '', next)])).finally(() => viewport.invalidate())
  })
}

function commitNotes(label: string, edit: (notes: readonly DocNote[]) => readonly DocNote[] | null): void {
  mutate(label, () => {
    const notes = edit(notesOf())
    return notes ? { notes } : null
  })
}

function commitCounts(label: string, edit: (groups: CountGroup[]) => readonly CountGroup[] | null): void {
  mutate(label, () => {
    const counts = edit(groupsWithActive())
    return counts ? { counts } : null
  })
}

export function noteAt(x: number, y: number, zoom: number): number {
  const notes = notesOf()
  for (let i = notes.length - 1; i >= 0; i--) {
    const n = notes[i]!
    if (x >= n.x - 2 / zoom && x <= n.x + 18 / zoom && y >= n.y - 2 / zoom && y <= n.y + 18 / zoom) return i
  }
  return -1
}

export function addNote(x: number, y: number): void {
  const author = store.state.noteAuthor
  const note: DocNote = { x: Math.round(x), y: Math.round(y), text: '', ...(author ? { author } : {}), color: NOTE_YELLOW }
  store.set((s) => ({ noteSelected: notesOf().length, panels: { ...s.panels, history: false, navigator: false, info: false, histogram: false, type: false, brush: false, comps: false, notes: true } }))
  commitNotes('New Note', (notes) => [...notes, note])
}

export function selectNote(index: number | null): void {
  store.set((s) => ({ noteSelected: index, ...(index !== null ? { panels: { ...s.panels, history: false, navigator: false, info: false, histogram: false, type: false, brush: false, comps: false, notes: true } } : {}) }))
  viewport.invalidate()
}

export function setNoteText(index: number, text: string): void {
  commitNotes('Edit Note', (notes) => (!notes[index] || notes[index]!.text === text ? null : notes.map((n, i) => (i === index ? { ...n, text } : n))))
}

export function moveNote(index: number, x: number, y: number): void {
  commitNotes('Move Note', (notes) => (notes[index] ? notes.map((n, i) => (i === index ? { ...n, x: Math.round(x), y: Math.round(y) } : n)) : null))
}

export function deleteNote(index: number): void {
  store.set({ noteSelected: null })
  commitNotes('Delete Note', (notes) => (notes[index] ? notes.filter((_, i) => i !== index) : null))
}

export function clearNotes(): void {
  store.set({ noteSelected: null })
  commitNotes('Delete All Notes', (notes) => (notes.length ? [] : null))
}

export function countPointAt(x: number, y: number, zoom: number): number {
  const group = countsOf()[store.state.countGroup]
  if (!group) return -1
  return group.points.findIndex(([px, py]) => Math.hypot((px - x) * zoom, (py - y) * zoom) <= 6)
}

function groupsWithActive(): CountGroup[] {
  const groups = [...countsOf()]
  while (groups.length <= store.state.countGroup) groups.push({ name: `Count Group ${groups.length + 1}`, color: COUNT_COLORS[groups.length % COUNT_COLORS.length]!, visible: true, points: [] })
  return groups
}

export function addCountPoint(x: number, y: number): void {
  const at = store.state.countGroup
  commitCounts('Count', (groups) => {
    const g = groups[at]!
    groups[at] = { ...g, points: [...g.points, [Math.round(x), Math.round(y)]] }
    return groups
  })
}

export function removeCountPoint(index: number): void {
  const at = store.state.countGroup
  commitCounts('Delete Count', (groups) => {
    const g = groups[at]!
    groups[at] = { ...g, points: g.points.filter((_, i) => i !== index) }
    return groups
  })
}

export function newCountGroup(): void {
  const index = Math.max(countsOf().length, store.state.countGroup + 1)
  store.set({ countGroup: index })
  commitCounts('New Count Group', (groups) => groups)
}

export function updateCountGroup(patch: Partial<CountGroup>): void {
  const at = store.state.countGroup
  commitCounts('Count Group', (groups) => {
    groups[at] = { ...groups[at]!, ...patch }
    return groups
  })
}

export function clearCount(): void {
  const at = store.state.countGroup
  commitCounts('Clear Count', (groups) => {
    if (!groups[at]?.points.length) return null
    groups[at] = { ...groups[at]!, points: [] }
    return groups
  })
}
