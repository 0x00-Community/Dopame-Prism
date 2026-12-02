import { store } from '../../state/store.ts'
import type { AppState } from '../../state/store.ts'
import type { FilterPreview } from '../../model/types.ts'
import { finishWorkerFilter, previewWorkerFilter } from './filters.ts'
import { guardLayer } from '../core/guard.ts'
import { viewport } from '../../platform/viewport.ts'

export type BlurGalleryKey = 'iris' | 'tiltShift' | 'fieldBlur'
type Draft<K extends BlurGalleryKey> = NonNullable<AppState[K]>

export interface BlurGallerySpec<K extends BlurGalleryKey> {
  readonly key: K
  readonly name: string
  readonly init: (width: number, height: number) => Draft<K>
  readonly filterOf: (draft: Draft<K>) => FilterPreview | null
}

export interface BlurGallery<K extends BlurGalleryKey> {
  readonly current: () => Draft<K> | null
  readonly begin: () => void
  readonly set: (draft: Draft<K>, preview?: boolean) => void
  readonly preview: () => void
  readonly commit: () => void
  readonly cancel: () => void
}

export const BLUR_PREVIEW_DELAY = 250

export function blurGallery<K extends BlurGalleryKey>(spec: BlurGallerySpec<K>): BlurGallery<K> {
  let timer: ReturnType<typeof setTimeout> | null = null
  const current = () => store.state[spec.key] as Draft<K> | null
  const put = (draft: Draft<K> | null, extra: Partial<AppState> = {}) => store.set({ [spec.key]: draft, ...extra } as Partial<AppState>)
  const stop = () => {
    if (timer) clearTimeout(timer)
    timer = null
  }
  const schedule = () => {
    if (timer) clearTimeout(timer)
    timer = setTimeout(() => {
      timer = null
      const draft = current()
      if (draft) void previewWorkerFilter(spec.filterOf(draft))
    }, BLUR_PREVIEW_DELAY)
  }
  return {
    current,
    begin() {
      const doc = store.doc
      if (!doc) return
      const layer = guardLayer(doc, {
        group: `use ${spec.name}`,
        hidden: `use ${spec.name}`,
        text: `using ${spec.name}`,
        mask: 'Blur Gallery on layer masks is not supported yet.',
        locks: { verb: `use ${spec.name}`, refuse: ['pixels'] },
      })
      if (!layer) return
      const { width, height } = doc.snapshot
      put(spec.init(width, height), { menu: null })
      schedule()
      viewport.invalidate()
    },
    set(draft, preview = true) {
      put(draft)
      if (preview) schedule()
      viewport.invalidate()
    },
    preview: schedule,
    commit() {
      const draft = current()
      if (!draft) return
      stop()
      put(null)
      const filter = spec.filterOf(draft)
      if (filter) void finishWorkerFilter(filter)
      else void previewWorkerFilter(null)
      viewport.invalidate()
    },
    cancel() {
      stop()
      put(null)
      void previewWorkerFilter(null)
      viewport.invalidate()
    },
  }
}
