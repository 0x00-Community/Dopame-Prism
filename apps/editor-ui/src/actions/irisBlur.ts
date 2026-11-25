import { store } from '../state/store.ts'
import type { FilterPreview, IrisBlur } from '../model/types.ts'
import { finishWorkerFilter, previewWorkerFilter } from './filters.ts'
import { guardLayer } from './guard.ts'
import { viewport } from './internal.ts'

let timer: ReturnType<typeof setTimeout> | null = null

function filterOf(i: IrisBlur): FilterPreview {
  return { kind: 'iris_blur', radius: 1, iris: i }
}

function schedule(): void {
  if (timer) clearTimeout(timer)
  timer = setTimeout(() => {
    timer = null
    const i = store.state.iris
    if (i) void previewWorkerFilter(filterOf(i))
  }, 250)
}

export function beginIrisBlur(): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, {
    group: 'use Iris Blur',
    hidden: 'use Iris Blur',
    text: 'using Iris Blur',
    mask: 'Blur Gallery on layer masks is not supported yet.',
    locks: { verb: 'use Iris Blur', refuse: ['pixels'] },
  })
  if (!layer) return
  const { width, height } = doc.snapshot
  const r = Math.min(width, height) * 0.3
  store.set({ iris: { x: width / 2, y: height / 2, angle: 0, rx: r * 1.3, ry: r, focus: 0.5, blur: 15 }, menu: null })
  schedule()
  viewport.invalidate()
}

export function updateIrisBlur(patch: Partial<IrisBlur>, preview = true): void {
  const i = store.state.iris
  if (!i) return
  store.set({ iris: { ...i, ...patch } })
  if (preview) schedule()
  viewport.invalidate()
}

export function previewIrisBlur(): void {
  schedule()
}

export function commitIrisBlur(): void {
  const i = store.state.iris
  if (!i) return
  if (timer) clearTimeout(timer)
  timer = null
  store.set({ iris: null })
  void finishWorkerFilter(filterOf(i))
  viewport.invalidate()
}

export function cancelIrisBlur(): void {
  if (timer) clearTimeout(timer)
  timer = null
  store.set({ iris: null })
  void previewWorkerFilter(null)
  viewport.invalidate()
}
