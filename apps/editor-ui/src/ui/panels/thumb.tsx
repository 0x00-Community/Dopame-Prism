import { useMemo } from 'react'
import type { Thumb } from '../../core/session.ts'
import { ImageCanvas } from '../widgets.tsx'

function thumbPixels(thumb: Thumb | undefined): { w: number; h: number; data: Uint8ClampedArray } | null {
  if (!thumb || thumb.width === 0) return null
  const { width: w, height: h, data } = thumb
  const out = new Uint8ClampedArray(w * h * 4)
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = (y * w + x) * 4
      const check = ((x >> 2) + (y >> 2)) & 1 ? 204 : 255
      const a = data[i + 3]! / 255
      out[i] = data[i]! * a + check * (1 - a)
      out[i + 1] = data[i + 1]! * a + check * (1 - a)
      out[i + 2] = data[i + 2]! * a + check * (1 - a)
      out[i + 3] = 255
    }
  }
  return { w, h, data: out }
}

export function LayerThumb({ thumb, target }: { thumb: Thumb | undefined; target?: boolean }) {
  const px = useMemo(() => thumbPixels(thumb), [thumb])
  return <div className={target ? 'layer-thumb target' : 'layer-thumb'}>{px ? <ImageCanvas width={px.w} height={px.h} data={px.data} /> : null}</div>
}
