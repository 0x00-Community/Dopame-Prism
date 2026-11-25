import { useMemo } from 'react'
import type { Thumb } from '../../session/session.ts'
import type { PathAnchor, Subpath, VectorMaskWire } from '../../model/types.ts'
import { ImageCanvas } from '../widgets/widgets.tsx'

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

export const pathData = (subpaths: readonly Subpath[]): string =>
  subpaths
    .map((sp) => {
      const a = sp.anchors
      if (a.length === 0) return ''
      const seg = (p: PathAnchor, q: PathAnchor) => ` C${p[4]} ${p[5]} ${q[2]} ${q[3]} ${q[0]} ${q[1]}`
      let d = `M${a[0]![0]} ${a[0]![1]}`
      for (let i = 1; i < a.length; i++) d += seg(a[i - 1]!, a[i]!)
      return sp.closed ? `${d}${seg(a[a.length - 1]!, a[0]!)} Z` : d
    })
    .join(' ')

export function VectorMaskThumb({ mask, width, height, target }: { mask: VectorMaskWire; width: number; height: number; target?: boolean }) {
  const d = useMemo(() => pathData(mask.subpaths), [mask.subpaths])
  const scale = 34 / Math.max(1, width, height)
  const w = Math.max(1, Math.round(width * scale))
  const h = Math.max(1, Math.round(height * scale))
  const shown = '#ffffff'
  const hidden = '#7c7c7c'
  return (
    <div className={target ? 'layer-thumb target' : 'layer-thumb'}>
      <svg className="vector-thumb" width={w} height={h} viewBox={`0 0 ${width} ${height}`} preserveAspectRatio="none">
        <rect x={0} y={0} width={width} height={height} fill={mask.invert ? shown : hidden} />
        {d ? <SubpathShapes subpaths={mask.subpaths} fill={mask.invert ? hidden : shown} hole={mask.invert ? shown : hidden} /> : null}
      </svg>
    </div>
  )
}

export function SubpathShapes({ subpaths, fill, hole }: { subpaths: readonly Subpath[]; fill: string; hole: string }) {
  return (
    <>
      {subpaths.map((sp, i) => (
        <path key={i} d={pathData([sp])} fill={sp.op === 'subtract' ? hole : fill} />
      ))}
    </>
  )
}
