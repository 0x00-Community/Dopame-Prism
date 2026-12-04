import { store } from '../../state/store.ts'
import { viewport } from '../../platform/viewport.ts'
import { guarded } from '../core/internal.ts'
import { textOp } from './text.ts'
import type { TextSpec } from '../../paint/text.ts'

export function previewTypePath(layerId: string, spec: TextSpec): void {
  const doc = store.doc
  if (!doc) return
  if (store.state.typePathDrag?.layerId !== layerId) doc.display.setHidden(layerId)
  store.set({ typePathDrag: { layerId, spec } })
  viewport.invalidate()
}

function endTypePath(): void {
  store.doc?.display.setHidden(null)
  store.set({ typePathDrag: null })
  viewport.invalidate()
}

export function commitTypePath(label: string): void {
  const doc = store.doc
  const drag = store.state.typePathDrag
  if (!doc || !drag) return
  const node = doc.layers.find((n) => n.id === drag.layerId)
  if (!node?.text || JSON.stringify(node.text) === JSON.stringify(drag.spec)) return endTypePath()
  void guarded(async () => {
    const made = await textOp('text.update', drag.layerId, drag.spec)
    await doc.commit(label, [made.edit], { ...(made.bin ? { bin: made.bin } : {}), onApply: endTypePath })
  }).finally(endTypePath)
}
