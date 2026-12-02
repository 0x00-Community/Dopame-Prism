import type { TiltShift } from '../../model/types.ts'
import { blurGallery } from './blurGallery.ts'

const tilt = blurGallery({
  key: 'tiltShift',
  name: 'Tilt-Shift',
  init: (width, height) => ({ x: width / 2, y: height / 2, angle: 0, focus: height * 0.15, transition: height * 0.2, blur: 15 }),
  filterOf: (t) => ({ kind: 'tilt_shift', radius: 1, tilt: t }),
})

export const beginTiltShift = tilt.begin
export const previewTiltShift = tilt.preview
export const commitTiltShift = tilt.commit
export const cancelTiltShift = tilt.cancel

export function updateTiltShift(patch: Partial<TiltShift>, preview = true): void {
  const t = tilt.current()
  if (t) tilt.set({ ...t, ...patch }, preview)
}
