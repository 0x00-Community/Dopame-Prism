import { op } from '../../model/ops.ts'
import { store } from '../../state/store.ts'
import { guarded } from '../core/internal.ts'
import { buildStack, fileSource } from './loadStack.ts'
import { pickImages } from '../../platform/fileAccess.ts'
import { notify } from '../../state/notify.ts'
import { refuseInWorkspace } from '../core/modal.ts'

export function mergeToHdr(align: boolean, keepSources: boolean): Promise<void> {
  if (refuseInWorkspace('merge to HDR')) return Promise.resolve()
  return guarded(async () => {
    const files = await pickImages()
    if (!files || files.length < 2) {
      if (files && files.length === 1) notify('refusal', 'Merge to HDR Pro needs at least two exposures.')
      return
    }
    const t0 = performance.now()
    const doc = await buildStack(files.map(fileSource), 'Untitled_HDR', align)
    const sources = doc.layers.map((n) => n.id)
    store.set({ status: `Merge to HDR Pro: fusing ${sources.length} exposures…` })
    const t1 = performance.now()
    await doc.commit('Merge to HDR Pro', [
      op('layers.stack', '', { ids: sources, mode: 'exposure_fusion', name: 'Merged' }),
      ...(keepSources ? sources.map((id) => op('layer.visibility.set', id, { visible: false })) : sources.map((id) => op('layer.delete', id, {}))),
    ])
    const fuse = Math.round(performance.now() - t1)
    const merged = doc.layers.find((n) => n.name === 'Merged')
    if (merged) doc.selectLayers([merged.id], merged.id)
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    notify('info', `Merge to HDR Pro: ${files.length} exposures fused into ${doc.snapshot.width} × ${doc.snapshot.height} (fusion ${fuse} ms, total ${seconds} s)`)
  }) as Promise<void>
}
