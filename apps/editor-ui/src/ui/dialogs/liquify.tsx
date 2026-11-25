import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { LiquifyField, renderMesh, type LiquifyBrush, type LiquifyTool, type NodeBox } from '../../model/liquify.ts'
import { store } from '../../state/store.ts'
import { Check, Field, Icon, Slider, type IconName } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

const TOOLS: readonly { id: LiquifyTool; label: string; key: string; icon: IconName }[] = [
  { id: 'warp', label: 'Forward Warp Tool', key: 'w', icon: 'pointer' },
  { id: 'reconstruct', label: 'Reconstruct Tool', key: 'r', icon: 'rotateCcw' },
  { id: 'twirl', label: 'Twirl Clockwise Tool', key: 'c', icon: 'rotateCw' },
  { id: 'pucker', label: 'Pucker Tool', key: 's', icon: 'shrink' },
  { id: 'bloat', label: 'Bloat Tool', key: 'b', icon: 'expand' },
]

const UNDO_DEPTH = 16
const MESH_CSS = 24

interface Stage {
  readonly source: actions.LiquifySource
  readonly field: LiquifyField
  readonly original: ImageData
  readonly warped: ImageData
  readonly grid: ImageData
}

export function LiquifyDialog() {
  const [stage, setStage] = useState<Stage | null>(null)
  const [tool, setTool] = useState<LiquifyTool>('warp')
  const [size, setSize] = useState(100)
  const [density, setDensity] = useState(50)
  const [pressure, setPressure] = useState(100)
  const [rate, setRate] = useState(80)
  const [mesh, setMesh] = useState(false)
  const [preview, setPreview] = useState(true)
  const [scale, setScale] = useState(1)
  const area = useRef<HTMLDivElement>(null)
  const view = useRef<HTMLCanvasElement>(null)
  const meshView = useRef<HTMLCanvasElement>(null)
  const over = useRef<HTMLCanvasElement>(null)
  const undo = useRef<Float32Array[]>([])
  const pointer = useRef<{ x: number; y: number; alt: boolean; down: boolean } | null>(null)
  const timer = useRef<ReturnType<typeof setInterval> | null>(null)
  const brush: LiquifyBrush = { size, density, pressure, rate }
  const live = useRef({ brush, tool, mesh, preview, scale })
  live.current = { brush, tool, mesh, preview, scale }

  useEffect(() => {
    let gone = false
    void actions.readLiquifySource().then((source) => {
      if (gone) return
      if (!source) return close()
      const original = new ImageData(new Uint8ClampedArray(source.rgba), source.pw, source.ph)
      const warped = new ImageData(new Uint8ClampedArray(source.rgba), source.pw, source.ph)
      const grid = new ImageData(source.pw, source.ph)
      setSize(Math.max(1, Math.round(Math.min(source.width, source.height) / 8)))
      setStage({ source, field: new LiquifyField(source.width, source.height, source.pw, source.ph), original, warped, grid })
    })
    return () => {
      gone = true
      if (timer.current) clearInterval(timer.current)
    }
  }, [])

  useEffect(() => {
    if (!stage || !area.current) return
    const fit = () => {
      const box = area.current!.getBoundingClientRect()
      setScale(Math.min((box.width - 24) / stage.source.pw, (box.height - 24) / stage.source.ph))
    }
    fit()
    const watch = new ResizeObserver(fit)
    watch.observe(area.current)
    return () => watch.disconnect()
  }, [stage])

  const paint = (box: NodeBox | null) => {
    const ctx = view.current?.getContext('2d')
    if (!stage || !ctx) return
    if (!live.current.preview) return ctx.putImageData(stage.original, 0, 0)
    if (box) {
      const r = stage.field.render(stage.source.rgba, stage.warped.data, box)
      ctx.putImageData(stage.warped, 0, 0, r.x, r.y, r.w, r.h)
    } else ctx.putImageData(stage.warped, 0, 0)
    const grid = meshView.current?.getContext('2d')
    if (!grid || !live.current.mesh) return
    const spacing = MESH_CSS / ((live.current.scale * stage.source.pw) / stage.source.width)
    const r = renderMesh(stage.field, stage.grid.data, box ?? stage.field.all, spacing)
    grid.putImageData(stage.grid, 0, 0, r.x, r.y, r.w, r.h)
  }

  const drawOverlay = () => {
    const canvas = over.current
    const ctx = canvas?.getContext('2d')
    if (!stage || !canvas || !ctx) return
    const dpr = window.devicePixelRatio || 1
    const { pw, ph, width } = stage.source
    const cssW = pw * live.current.scale
    const cssH = ph * live.current.scale
    if (canvas.width !== Math.round(cssW * dpr)) canvas.width = Math.round(cssW * dpr)
    if (canvas.height !== Math.round(cssH * dpr)) canvas.height = Math.round(cssH * dpr)
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
    ctx.clearRect(0, 0, cssW, cssH)
    const k = cssW / width
    const p = pointer.current
    if (p) {
      ctx.lineWidth = 1
      ctx.strokeStyle = 'rgba(0,0,0,0.6)'
      ctx.beginPath()
      ctx.arc(p.x * k, p.y * k, (live.current.brush.size / 2) * k + 1, 0, Math.PI * 2)
      ctx.stroke()
      ctx.strokeStyle = 'rgba(255,255,255,0.9)'
      ctx.beginPath()
      ctx.arc(p.x * k, p.y * k, (live.current.brush.size / 2) * k, 0, Math.PI * 2)
      ctx.stroke()
    }
  }

  useEffect(() => {
    paint(null)
    drawOverlay()
  }, [stage, scale, preview, mesh, size])

  const docPoint = (e: { clientX: number; clientY: number }) => {
    const box = over.current!.getBoundingClientRect()
    return { x: ((e.clientX - box.left) / box.width) * stage!.source.width, y: ((e.clientY - box.top) / box.height) * stage!.source.height }
  }

  const dab = () => {
    const p = pointer.current
    if (!stage || !p) return
    const { brush: b, tool: t } = live.current
    const f = stage.field
    const box =
      t === 'reconstruct'
        ? f.reconstruct(p.x, p.y, b)
        : t === 'twirl'
          ? f.twirl(p.x, p.y, b, !p.alt)
          : t === 'pucker' || t === 'bloat'
            ? f.scale(p.x, p.y, b, (t === 'bloat') !== p.alt)
            : null
    paint(box)
    drawOverlay()
  }

  const down = (e: React.PointerEvent<HTMLCanvasElement>) => {
    if (!stage || e.button !== 0) return
    e.currentTarget.setPointerCapture(e.pointerId)
    undo.current = [...undo.current.slice(-(UNDO_DEPTH - 1)), stage.field.snapshot()]
    pointer.current = { ...docPoint(e), alt: e.altKey, down: true }
    if (live.current.tool !== 'warp') {
      dab()
      timer.current = setInterval(dab, 30)
    }
  }

  const move = (e: React.PointerEvent<HTMLCanvasElement>) => {
    if (!stage) return
    const p = docPoint(e)
    const last = pointer.current
    pointer.current = { ...p, alt: e.altKey, down: !!last?.down }
    if (last?.down && live.current.tool === 'warp') paint(stage.field.warp(last.x, last.y, p.x, p.y, live.current.brush))
    drawOverlay()
  }

  const up = () => {
    if (timer.current) clearInterval(timer.current)
    timer.current = null
    if (pointer.current) pointer.current = { ...pointer.current, down: false }
  }

  const leave = () => {
    if (pointer.current?.down) return
    pointer.current = null
    drawOverlay()
  }

  const restoreAll = () => {
    if (!stage) return
    undo.current = [...undo.current.slice(-(UNDO_DEPTH - 1)), stage.field.snapshot()]
    stage.field.restore(null)
    paint(stage.field.all)
    drawOverlay()
  }

  const stepBack = () => {
    const prev = undo.current.pop()
    if (!stage || !prev) return
    stage.field.restore(prev)
    paint(stage.field.all)
    drawOverlay()
  }

  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      const t = e.target as HTMLElement | null
      if (t && (t.tagName === 'INPUT' || t.tagName === 'TEXTAREA')) return
      const k = e.key.toLowerCase()
      if ((e.metaKey || e.ctrlKey) && k === 'z') {
        e.preventDefault()
        return stepBack()
      }
      if (e.metaKey || e.ctrlKey) return
      const hit = TOOLS.find((x) => x.key === k)
      if (hit) return setTool(hit.id)
      if (e.code === 'BracketRight') setSize((s) => Math.min(15000, Math.round(s * 1.1) + 1))
      if (e.code === 'BracketLeft') setSize((s) => Math.max(1, Math.round(s / 1.1) - 1))
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [stage])

  const ok = () => {
    up()
    close()
    if (stage) actions.commitLiquify(stage.source, stage.field)
  }
  const cancel = () => {
    up()
    close()
  }
  useEnter(ok)
  useCancel(cancel)

  const doc = store.doc
  const zoom = stage ? (scale * stage.source.pw) / stage.source.width : 0
  const slider = (label: string, value: number, min: number, max: number, set: (v: number) => void, disabled = false) => (
    <Field label={label}>
      <span className={disabled ? 'disabled' : ''}>
        <Slider value={value} min={min} max={max} format={(v) => `${v}`} onChange={set} width={150} />
      </span>
    </Field>
  )
  return (
    <div className="dialog-backdrop">
      <div className="liquify">
        <div className="dialog-title">Liquify ({doc?.snapshot.name ?? ''})</div>
        <div className="liquify-body">
          <div className="liquify-tools">
            {TOOLS.map((t) => (
              <button
                key={t.id}
                className={tool === t.id ? 'tool active' : 'tool'}
                title={`${t.label} (${t.key.toUpperCase()})`}
                onPointerUp={() => setTool(t.id)}
              >
                <Icon name={t.icon} size={17} />
              </button>
            ))}
          </div>
          <div className="liquify-area" ref={area}>
            {stage ? (
              <div className="liquify-frame" style={{ width: stage.source.pw * scale, height: stage.source.ph * scale }}>
                <canvas ref={view} width={stage.source.pw} height={stage.source.ph} />
                <canvas ref={meshView} width={stage.source.pw} height={stage.source.ph} hidden={!mesh} />
                <canvas
                  ref={over}
                  className="liquify-over"
                  onPointerDown={down}
                  onPointerMove={move}
                  onPointerUp={up}
                  onPointerCancel={up}
                  onPointerLeave={leave}
                />
              </div>
            ) : (
              <span className="muted">Loading…</span>
            )}
            <span className="liquify-zoom">{stage ? `${(zoom * 100).toFixed(zoom < 0.1 ? 1 : 0)}%` : ''}</span>
          </div>
          <div className="liquify-props dialog-body column adjust">
            <span className="dialog-section">Brush Tool Options</span>
            {slider('Size:', size, 1, 15000, setSize)}
            {slider('Density:', density, 0, 100, setDensity)}
            {slider('Pressure:', pressure, 1, 100, setPressure)}
            {slider('Rate:', rate, 0, 100, setRate, tool === 'warp')}
            <span className="dialog-section">Reconstruct Options</span>
            <button onPointerUp={restoreAll}>Restore All</button>
            <span className="dialog-section">View Options</span>
            <Check label="Show Mesh" checked={mesh} onChange={setMesh} />
            <div className="liquify-actions">
              <Check label="Preview" checked={preview} onChange={setPreview} />
              <button onPointerUp={cancel}>Cancel</button>
              <button className="primary" onPointerUp={ok}>
                OK
              </button>
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}
