import { useRef, useState, type PointerEvent as ReactPointerEvent } from 'react'
import { CONTOUR_PRESETS, LINEAR_CONTOUR, contourPath, movePoint, removePoint, sameContour, toggleCorner, withPoint } from '../../model/contours.ts'
import type { ContourWire } from '../../model/types.ts'
import { Check } from './widgets.tsx'

const THUMB = 30
const EDITOR = 180
const HIT = 7

function Thumb({ contour, size = THUMB }: { contour: ContourWire; size?: number }) {
  return (
    <svg className="contour-thumb" width={size} height={size} viewBox={`0 0 ${size} ${size}`}>
      <path d={`${contourPath(contour, size)} L${size},${size} L0,${size} Z`} className="contour-fill" />
      <path d={contourPath(contour, size)} className="contour-line" />
    </svg>
  )
}

function ContourEditor({ value, onChange }: { value: ContourWire; onChange: (c: ContourWire) => void }) {
  const box = useRef<SVGSVGElement>(null)
  const drag = useRef<{ index: number; contour: ContourWire } | null>(null)
  const [selected, setSelected] = useState<number | null>(null)
  const at = (e: ReactPointerEvent): [number, number] => {
    const r = box.current?.getBoundingClientRect()
    if (!r) return [0, 0]
    return [((e.clientX - r.left) / r.width) * 255, (1 - (e.clientY - r.top) / r.height) * 255]
  }
  const down = (e: ReactPointerEvent<SVGSVGElement>) => {
    const [x, y] = at(e)
    const scale = 255 / EDITOR
    let index = value.points.findIndex((p) => Math.hypot(p[0] - x, p[1] - y) <= HIT * scale)
    let next = value
    if (index < 0) {
      next = withPoint(value, x, y)
      index = next.points.findIndex((p) => p[0] === Math.round(x))
      if (index < 0) return
      onChange(next)
    } else if (e.altKey) {
      onChange(removePoint(value, index))
      setSelected(null)
      return
    }
    setSelected(index)
    e.currentTarget.setPointerCapture(e.pointerId)
    drag.current = { index, contour: next }
  }
  const move = (e: ReactPointerEvent<SVGSVGElement>) => {
    const d = drag.current
    if (!d) return
    const [x, y] = at(e)
    d.contour = movePoint(d.contour, d.index, x, y)
    onChange(d.contour)
  }
  const up = () => {
    drag.current = null
  }
  const grid = [0.25, 0.5, 0.75].map((f) => f * EDITOR)
  const sel = selected !== null ? value.points[selected] : undefined
  return (
    <div className="contour-editor">
      <svg ref={box} width={EDITOR} height={EDITOR} viewBox={`0 0 ${EDITOR} ${EDITOR}`} onPointerDown={down} onPointerMove={move} onPointerUp={up} onPointerCancel={up}>
        <rect x={0} y={0} width={EDITOR} height={EDITOR} className="contour-editor-bg" />
        {grid.map((g) => (
          <g key={g}>
            <line x1={g} y1={0} x2={g} y2={EDITOR} className="contour-grid" />
            <line x1={0} y1={g} x2={EDITOR} y2={g} className="contour-grid" />
          </g>
        ))}
        <path d={contourPath(value, EDITOR, 180)} className="contour-line" />
        {value.points.map((p, i) => (
          <rect
            key={i}
            x={(p[0] / 255) * EDITOR - 3}
            y={EDITOR - (p[1] / 255) * EDITOR - 3}
            width={6}
            height={6}
            className={i === selected ? 'contour-point selected' : 'contour-point'}
          />
        ))}
      </svg>
      <div className="contour-editor-side">
        <span className="muted">{value.name}</span>
        <span>Input: {sel ? Math.round(sel[0] / 2.55) : '—'}%</span>
        <span>Output: {sel ? Math.round(sel[1] / 2.55) : '—'}%</span>
        <Check label="Corner" checked={!!sel && sel.length === 3 && sel[2]} disabled={selected === null} onChange={() => selected !== null && onChange(toggleCorner(value, selected))} />
        <span className="muted">Click to add a point, drag to move, Alt-click to remove.</span>
      </div>
    </div>
  )
}

export function ContourPicker({
  value,
  antiAliased,
  onChange,
  onAntiAliased,
}: {
  value: ContourWire | undefined
  antiAliased: boolean
  onChange: (c: ContourWire) => void
  onAntiAliased: (on: boolean) => void
}) {
  const [open, setOpen] = useState<'presets' | 'editor' | null>(null)
  const contour = value ?? LINEAR_CONTOUR
  return (
    <span className="contour-picker">
      <span className="contour-well" title={`${contour.name} — click to edit the contour`} data-contour={contour.name} onPointerUp={() => setOpen(open === 'editor' ? null : 'editor')}>
        <Thumb contour={contour} />
      </span>
      <span className="contour-arrow" role="button" title="Contour presets" onPointerUp={() => setOpen(open === 'presets' ? null : 'presets')}>
        ▾
      </span>
      <Check label="Anti-aliased" checked={antiAliased} onChange={onAntiAliased} />
      {open === 'presets' ? (
        <span className="contour-presets">
          {CONTOUR_PRESETS.map((c) => (
            <span
              key={c.name}
              className={sameContour(c, contour) ? 'contour-preset selected' : 'contour-preset'}
              title={c.name}
              data-contour={c.name}
              onPointerUp={() => {
                onChange(c)
                setOpen(null)
              }}
            >
              <Thumb contour={c} />
            </span>
          ))}
        </span>
      ) : null}
      {open === 'editor' ? <ContourEditor value={contour} onChange={onChange} /> : null}
    </span>
  )
}
