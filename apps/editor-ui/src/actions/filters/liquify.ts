import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { LiquifyField } from '../../model/liquify.ts'
import { guarded } from '../core/internal.ts'
import { guardLayer, type LayerGuard } from '../core/guard.ts'

const PREVIEW_MAX = 1400

const GUARD: LayerGuard = {
  group: 'use Liquify',
  hidden: 'use Liquify',
  text: 'using Liquify',
  mask: 'Liquify on layer masks is not supported yet.',
  locks: { verb: 'use Liquify', refuse: ['pixels'] },
}

export interface LiquifySource {
  readonly layerId: string
  readonly name: string
  readonly width: number
  readonly height: number
  readonly pw: number
  readonly ph: number
  readonly rgba: Uint8Array
}

export function openLiquify(): void {
  const doc = store.doc
  if (!doc || !guardLayer(doc, GUARD)) return
  store.set({ dialog: 'liquify' })
}

export async function readLiquifySource(): Promise<LiquifySource | null> {
  const doc = store.doc
  const layer = doc && guardLayer(doc, GUARD)
  if (!doc || !layer) return null
  const { width, height } = doc.snapshot
  let level = 0
  while (level < 4 && Math.max(width, height) / 2 ** level > PREVIEW_MAX) level++
  const { rect, rgba } = await doc.readLayerLevel(layer.id, level)
  return { layerId: layer.id, name: layer.name, width, height, pw: rect.w, ph: rect.h, rgba }
}

export function commitLiquify(source: LiquifySource, field: LiquifyField): void {
  const doc = store.doc
  if (!doc || field.empty) return
  const bin = new Uint8Array(field.d.buffer.slice(0))
  store.set({ status: 'Liquify…' })
  void guarded(async () => {
    await doc.commit('Liquify', [op('filter.liquify', source.layerId, { gw: field.gw, gh: field.gh, binary_index: 0 })], { bin })
    store.set({ status: '' })
  })
}
