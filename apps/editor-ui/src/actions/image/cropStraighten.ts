import { op } from '../../model/ops.ts'
import { call } from '../../platform/rpc.ts'
import { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { displayFactory } from '../../session/displayFactory.ts'
import { guarded } from '../core/internal.ts'
import { adoptWhenReady } from '../core/view.ts'
import { notify } from '../../state/notify.ts'
import { refuseInWorkspace } from '../core/modal.ts'

export interface FoundPhoto {
  readonly cx: number
  readonly cy: number
  readonly width: number
  readonly height: number
  readonly angle: number
}

export function straightenMatrix(p: FoundPhoto, width: number, height: number): number[] {
  const a = (p.angle * Math.PI) / 180
  const ux = Math.cos(a)
  const uy = Math.sin(a)
  return [ux, uy, width / 2 - (p.cx * ux + p.cy * uy), -uy, ux, height / 2 - (-p.cx * uy + p.cy * ux), 0, 0, 1]
}

export function cropAndStraighten(): Promise<void> {
  if (refuseInWorkspace('crop and straighten photos')) return Promise.resolve()
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const t0 = performance.now()
    store.set({ status: 'Crop and Straighten Photos: looking for photos…' })
    await doc.idle()
    const { photos } = (await call<{ photos: FoundPhoto[] }>('image.find_photos', { document_id: doc.id })).result
    if (photos.length === 0) {
      notify('refusal', 'Crop and Straighten Photos: no separate photos were found on a plain background.')
      return
    }
    for (const [i, p] of photos.entries()) {
      const width = Math.max(1, Math.round(p.width))
      const height = Math.max(1, Math.round(p.height))
      const copy = await DocumentSession.duplicate(displayFactory(), doc, `${doc.snapshot.name} copy${photos.length > 1 ? ` ${i + 1}` : ''}`)
      await adoptWhenReady(copy, (d) => d.commit('Crop and Straighten', [op('canvas.perspective_crop', '', { matrix: straightenMatrix(p, width, height), width, height })]))
    }
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    const angles = photos.map((p) => `${p.angle.toFixed(1)}°`).join(', ')
    notify('info', `Crop and Straighten Photos: ${photos.length} photo${photos.length === 1 ? '' : 's'} (${angles}) in ${seconds} s`)
  }) as Promise<void>
}
