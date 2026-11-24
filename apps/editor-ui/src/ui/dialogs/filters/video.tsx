import { useRef } from 'react'
import { useSticky } from '../../../core/sticky.ts'
import type { FilterPreview } from '../../../core/types.ts'
import { close, Radios, useCancel, useEnter } from '../frame.tsx'
import { FilterDialog, useWorkerPreview } from './shared.tsx'

type Point = readonly [number, number]

export function DeInterlaceDialog() {
  const s = useSticky()
  const [eliminate, setEliminate] = s<'odd' | 'even'>('odd')
  const [create, setCreate] = s<'duplication' | 'interpolation'>('interpolation')
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'de_interlace', radius: 1, deinterlace: { eliminate, create } }
  const ok = useWorkerPreview(filter, preview)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="De-Interlace" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="dialog-section">Eliminate:</span>
      <Radios
        value={eliminate}
        options={[
          { id: 'odd', label: 'Odd Fields' },
          { id: 'even', label: 'Even Fields' },
        ]}
        onChange={setEliminate}
      />
      <span className="dialog-section">Create New Fields by:</span>
      <Radios
        value={create}
        options={[
          { id: 'duplication', label: 'Duplication' },
          { id: 'interpolation', label: 'Interpolation' },
        ]}
        onChange={setCreate}
      />
    </FilterDialog>
  )
}

export function shearOffset(points: readonly Point[], t: number): number {
  const c = [...points].sort((a, b) => a[0] - b[0])
  if (c.length === 0) return 0
  if (c.length === 1 || t <= c[0]![0]) return c[0]![1]
  if (t >= c[c.length - 1]![0]) return c[c.length - 1]![1]
  let k = 1
  while (k + 1 < c.length && c[k]![0] < t) k++
  const p1 = c[k - 1]!
  const p2 = c[k]!
  const p0 = k >= 2 ? c[k - 2]! : p1
  const p3 = k + 1 < c.length ? c[k + 1]! : p2
  const span = p2[0] - p1[0]
  const u = span > 0 ? (t - p1[0]) / span : 0
  const m1 = ((p2[1] - p0[1]) / Math.max(1e-9, p2[0] - p0[0])) * span
  const m2 = ((p3[1] - p1[1]) / Math.max(1e-9, p3[0] - p1[0])) * span
  const u2 = u * u
  const u3 = u2 * u
  return (2 * u3 - 3 * u2 + 1) * p1[1] + (u3 - 2 * u2 + u) * m1 + (-2 * u3 + 3 * u2) * p2[1] + (u3 - u2) * m2
}

const SIZE = 200
const DEFAULT: readonly Point[] = [
  [0, 0],
  [1, 0],
]

function ShearGraph({ points, onChange }: { points: readonly Point[]; onChange: (p: readonly Point[]) => void }) {
  const ref = useRef<SVGSVGElement>(null)
  const toPoint = (e: { clientX: number; clientY: number }): Point => {
    const box = ref.current!.getBoundingClientRect()
    const t = Math.min(1, Math.max(0, (e.clientY - box.top) / box.height))
    const dx = Math.min(0.5, Math.max(-0.5, (e.clientX - box.left) / box.width - 0.5))
    return [Math.round(t * 1000) / 1000, Math.round(dx * 1000) / 1000]
  }
  const x = (dx: number) => (dx + 0.5) * SIZE
  const y = (t: number) => t * SIZE
  const samples: string[] = []
  for (let i = 0; i <= 64; i++) {
    const t = i / 64
    samples.push(`${i === 0 ? 'M' : 'L'}${x(shearOffset(points, t)).toFixed(1)} ${y(t).toFixed(1)}`)
  }
  return (
    <svg
      ref={ref}
      className="shear-graph"
      width={SIZE}
      height={SIZE}
      viewBox={`0 0 ${SIZE} ${SIZE}`}
      role="img"
      aria-label="Shear curve"
      onPointerDown={(e) => {
        const at = toPoint(e)
        let index = points.findIndex((p) => Math.hypot((p[0] - at[0]) * SIZE, (p[1] - at[1]) * SIZE) <= 8)
        let next = [...points]
        if (index < 0) {
          next = [...next, at].sort((a, b) => a[0] - b[0])
          index = next.findIndex((p) => p === at)
          onChange(next)
        }
        const pinned = index === 0 || index === next.length - 1 ? next[index]![0] : null
        const target = ref.current!
        target.setPointerCapture(e.pointerId)
        const move = (ev: PointerEvent) => {
          const p = toPoint(ev)
          const moved: Point = [pinned ?? p[0], p[1]]
          next = next.map((q, i) => (i === index ? moved : q))
          onChange(next)
        }
        const up = () => {
          target.removeEventListener('pointermove', move)
          target.removeEventListener('pointerup', up)
          onChange([...next].sort((a, b) => a[0] - b[0]))
        }
        target.addEventListener('pointermove', move)
        target.addEventListener('pointerup', up)
      }}
    >
      <rect x={0} y={0} width={SIZE} height={SIZE} className="shear-bg" />
      {[0.25, 0.5, 0.75].map((g) => (
        <g key={g}>
          <line x1={g * SIZE} y1={0} x2={g * SIZE} y2={SIZE} className={g === 0.5 ? 'shear-axis' : 'shear-grid'} />
          <line x1={0} y1={g * SIZE} x2={SIZE} y2={g * SIZE} className="shear-grid" />
        </g>
      ))}
      <path d={samples.join(' ')} className="shear-curve" />
      {points.map((p, i) => (
        <rect key={i} x={x(p[1]) - 3} y={y(p[0]) - 3} width={6} height={6} className="shear-point" />
      ))}
    </svg>
  )
}

export function ShearDialog() {
  const s = useSticky()
  const [points, setPoints] = s<readonly Point[]>(DEFAULT)
  const [undefinedArea, setUndefinedArea] = s<'wrap' | 'repeat'>('wrap')
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'shear', radius: 1, shear: { points, undefined: undefinedArea } }
  const ok = useWorkerPreview(filter, preview, true, 150)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Shear" preview={preview} setPreview={setPreview} ok={ok}>
      <ShearGraph points={points} onChange={setPoints} />
      <button className="small shear-default" onClick={() => setPoints(DEFAULT)}>
        Default
      </button>
      <span className="dialog-section">Undefined Areas:</span>
      <Radios
        value={undefinedArea}
        options={[
          { id: 'wrap', label: 'Wrap Around' },
          { id: 'repeat', label: 'Repeat Edge Pixels' },
        ]}
        onChange={setUndefinedArea}
      />
    </FilterDialog>
  )
}
