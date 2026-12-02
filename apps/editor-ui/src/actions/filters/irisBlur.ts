import type { IrisBlur } from '../../model/types.ts'
import { blurGallery } from './blurGallery.ts'

const iris = blurGallery({
  key: 'iris',
  name: 'Iris Blur',
  init: (width, height) => {
    const r = Math.min(width, height) * 0.3
    return { x: width / 2, y: height / 2, angle: 0, rx: r * 1.3, ry: r, focus: 0.5, blur: 15 }
  },
  filterOf: (i) => ({ kind: 'iris_blur', radius: 1, iris: i }),
})

export const beginIrisBlur = iris.begin
export const previewIrisBlur = iris.preview
export const commitIrisBlur = iris.commit
export const cancelIrisBlur = iris.cancel

export function updateIrisBlur(patch: Partial<IrisBlur>, preview = true): void {
  const i = iris.current()
  if (i) iris.set({ ...i, ...patch }, preview)
}
