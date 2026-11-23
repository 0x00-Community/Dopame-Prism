import * as actions from '../../core/actions.ts'
import { store, useApp } from '../../core/store.ts'

// The Ruler tool's readout (Photoshop's options bar): start point, width / height,
// angle and length; Straighten Layer levels the measured line.
export function RulerOptions() {
  const r = useApp((s) => s.ruler)
  const dx = r ? r.x1 - r.x0 : 0
  const dy = r ? r.y1 - r.y0 : 0
  const angle = r ? (Math.atan2(-dy, dx) * 180) / Math.PI : 0
  const fmt = (v: number) => (r ? v.toFixed(1) : '')
  return (
    <>
      <span className="ruler-readout">
        X: <span className="mono">{fmt(r?.x0 ?? 0)}</span> Y: <span className="mono">{fmt(r?.y0 ?? 0)}</span> W: <span className="mono">{fmt(dx)}</span> H: <span className="mono">{fmt(dy)}</span> A: <span className="mono">{r ? `${angle.toFixed(1)}°` : ''}</span> L1: <span className="mono">{fmt(Math.hypot(dx, dy))}</span>
      </span>
      <span className="options-divider" />
      <button className="small" disabled={!r} onPointerUp={() => actions.straightenLayer()}>
        Straighten Layer
      </button>
      <button className="small" disabled={!r} onPointerUp={() => store.set({ ruler: null })}>
        Clear
      </button>
    </>
  )
}
