import { store } from '../state/store.ts'
import type { FilterPreview, TiltShift } from '../model/types.ts'
import { finishWorkerFilter, previewWorkerFilter } from './filters.ts'
import { guardLayer } from './guard.ts'
import { viewport } from './internal.ts'

let timer: ReturnType<typeof setTimeout> | null = null

function filterOf(t: TiltShift): FilterPreview {
  return { kind: 'tilt_shift', radius: 1, tilt: t }
}

function schedule(): void {
  if (timer) clearTimeout(timer)
  timer = setTimeout(() => {
    timer = null
    const t = store.state.tiltShift
    if (t) void previewWorkerFilter(filterOf(t))
  }, 250)
}

export function beginTiltShift(): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, {
    group: 'use Tilt-Shift',
    hidden: 'use Tilt-Shift',
    text: 'using Tilt-Shift',
    mask: 'Blur Gallery on layer masks is not supported yet.',
    locks: { verb: 'use Tilt-Shift', refuse: ['pixels'] },
  })
  if (!layer) return
  const { width, height } = doc.snapshot
  store.set({ tiltShift: { x: width / 2, y: height / 2, angle: 0, focus: height * 0.15, transition: height * 0.2, blur: 15 }, menu: null })
  schedule()
  viewport.invalidate()
}

export function updateTiltShift(patch: Partial<TiltShift>, preview = true): void {
  const t = store.state.tiltShift
  if (!t) return
  store.set({ tiltShift: { ...t, ...patch } })
  if (preview) schedule()
  viewport.invalidate()
}

export function previewTiltShift(): void {
  schedule()
}

export function commitTiltShift(): void {
  const t = store.state.tiltShift
  if (!t) return
  if (timer) clearTimeout(timer)
  timer = null
  store.set({ tiltShift: null })
  void finishWorkerFilter(filterOf(t))
  viewport.invalidate()
}

export function cancelTiltShift(): void {
  if (timer) clearTimeout(timer)
  timer = null
  store.set({ tiltShift: null })
  void previewWorkerFilter(null)
  viewport.invalidate()
}
