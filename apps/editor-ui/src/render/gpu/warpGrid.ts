import { patchBox, patchControl, type WarpMesh } from '../../model/geometry/warp.ts'
import type { Rect } from '../../model/types.ts'

export const WARP_BIN = 32

export function warpGridWeights(box: Rect, grid: Omit<WarpMesh, 'points'>, points: readonly number[], canvas: { readonly w: number; readonly h: number }): Float32Array<ArrayBuffer> {
  const mesh: WarpMesh = { ...grid, points }
  const boxes: number[] = []
  for (let j = 0; j < grid.rows; j++) for (let i = 0; i < grid.cols; i++) boxes.push(...patchBox(patchControl(mesh, i, j)))
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (let k = 0; k < boxes.length; k += 4) {
    x0 = Math.min(x0, boxes[k]!)
    y0 = Math.min(y0, boxes[k + 1]!)
    x1 = Math.max(x1, boxes[k + 2]!)
    y1 = Math.max(y1, boxes[k + 3]!)
  }
  const ox = Math.floor(x0)
  const oy = Math.floor(y0)
  const nbx = Math.max(1, Math.ceil((Math.ceil(x1) - ox) / WARP_BIN))
  const nby = Math.max(1, Math.ceil((Math.ceil(y1) - oy) / WARP_BIN))
  const bins: number[][] = Array.from({ length: nbx * nby }, () => [])
  const clampBin = (v: number, n: number) => Math.min(n - 1, Math.max(0, Math.floor(v / WARP_BIN)))
  for (let k = 0; k < boxes.length / 4; k++) {
    const bx0 = clampBin(boxes[k * 4]! - ox, nbx)
    const bx1 = clampBin(boxes[k * 4 + 2]! - ox, nbx)
    const by0 = clampBin(boxes[k * 4 + 1]! - oy, nby)
    const by1 = clampBin(boxes[k * 4 + 3]! - oy, nby)
    for (let by = by0; by <= by1; by++) for (let bx = bx0; bx <= bx1; bx++) bins[by * nbx + bx]!.push(k)
  }
  const offsets = [0]
  for (const list of bins) offsets.push(offsets[offsets.length - 1]! + list.length)
  return new Float32Array([box.x, box.y, box.w, box.h, grid.cols, grid.rows, canvas.w, canvas.h, ...points, ...grid.us, ...grid.vs, ...boxes, ox, oy, WARP_BIN, nbx, nby, ...offsets, ...bins.flat()])
}
