import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { useApp } from '../core/store.ts'
import { DabPath, DabShaper, ScatterDabs, hasDynamics, seeded } from '../tools/dabs.ts'
import { tipPixels } from './options/BrushPicker.tsx'
import { Check, Field, ImageCanvas, Panel, Slider } from './widgets.tsx'

const PREVIEW_W = 260
const PREVIEW_H = 70

function StrokePreview() {
  const key = useApp((s) => (s.tool === 'eraser' ? 'eraser' : 'brush'))
  const b = useApp((s) => s[key])
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx) return
    const dpr = window.devicePixelRatio || 1
    canvas.width = PREVIEW_W * dpr
    canvas.height = PREVIEW_H * dpr
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
    ctx.fillStyle = '#ffffff'
    ctx.fillRect(0, 0, PREVIEW_W, PREVIEW_H)
    const size = Math.min(b.size, 14)
    const path = new DabPath(size * b.roundness, b.spacing)
    const scatter = b.scattering ? new ScatterDabs(size, b, seeded(7)) : null
    const shaper = hasDynamics(b) ? new DabShaper(b, seeded(11)) : null
    const dabs: number[] = []
    const shapes: number[] = []
    for (let i = 0; i <= 120; i++) {
      const t = i / 120
      const x = 16 + t * (PREVIEW_W - 32)
      const y = PREVIEW_H / 2 + Math.sin(t * Math.PI * 2) * (PREVIEW_H / 2 - 16)
      const added = path.add(x, y)
      const placed = scatter ? scatter.apply(added) : added
      dabs.push(...placed)
      if (shaper) shapes.push(...shaper.apply(placed))
    }
    const r = size / 2
    for (let i = 0; i + 1 < dabs.length; i += 2) {
      const sh = shaper ? shapes.slice(i * 2, i * 2 + 4) : [1, 1, 0, 1]
      const rr = r * sh[0]!
      ctx.save()
      ctx.translate(dabs[i]!, dabs[i + 1]!)
      ctx.rotate((-(b.angle + sh[2]!) * Math.PI) / 180)
      ctx.scale(1, b.roundness * sh[3]!)
      const g = ctx.createRadialGradient(0, 0, rr * b.hardness, 0, 0, rr)
      g.addColorStop(0, `rgba(0,0,0,${b.flow * sh[1]!})`)
      g.addColorStop(1, 'rgba(0,0,0,0)')
      ctx.fillStyle = g
      ctx.beginPath()
      ctx.arc(0, 0, rr, 0, Math.PI * 2)
      ctx.fill()
      ctx.restore()
    }
  }, [JSON.stringify(b)])
  return <canvas ref={ref} className="brush-stroke-preview" style={{ width: PREVIEW_W, height: PREVIEW_H }} />
}

function BrushSettingsPage() {
  const key = useApp((s) => (s.tool === 'eraser' ? 'eraser' : 'brush'))
  const b = useApp((s) => s[key])
  const [section, setSection] = useState<'tip' | 'dynamics' | 'scatter' | 'transfer'>('tip')
  const row = (label: string, value: number, min: number, max: number, unit: string, set: (v: number) => void) => (
    <Field label={label}>
      <Slider value={value} min={min} max={max} format={(v) => `${v}${unit}`} onChange={set} width={104} />
    </Field>
  )
  return (
    <div className="brush-settings">
      <div className="brush-sections">
        <span className={section === 'tip' ? 'brush-section active' : 'brush-section'} onPointerUp={() => setSection('tip')}>
          Brush Tip Shape
        </span>
        <span className={section === 'dynamics' ? 'brush-section active' : 'brush-section'} onPointerUp={() => setSection('dynamics')}>
          <Check label="" checked={b.dynamics} onChange={(dynamics) => actions.adjustBrush({ dynamics })} />
          Shape Dynamics
        </span>
        <span className={section === 'scatter' ? 'brush-section active' : 'brush-section'} onPointerUp={() => setSection('scatter')}>
          <Check label="" checked={b.scattering} onChange={(scattering) => actions.adjustBrush({ scattering })} />
          Scattering
        </span>
        <span className={section === 'transfer' ? 'brush-section active' : 'brush-section'} onPointerUp={() => setSection('transfer')}>
          <Check label="" checked={b.transfer} onChange={(transfer) => actions.adjustBrush({ transfer })} />
          Transfer
        </span>
      </div>
      <div className="brush-controls">
        {section === 'tip' ? (
          <>
            <div className="brush-tip">
              <ImageCanvas width={56} height={56} data={tipPixels(56, b)} />
            </div>
            {row('Size:', b.size, 1, 500, ' px', (size) => actions.adjustBrush({ size }))}
            {row('Angle:', b.angle, -180, 180, '°', (angle) => actions.adjustBrush({ angle }))}
            {row('Roundness:', Math.round(b.roundness * 100), 1, 100, '%', (v) => actions.adjustBrush({ roundness: v / 100 }))}
            {row('Hardness:', Math.round(b.hardness * 100), 0, 100, '%', (v) => actions.adjustBrush({ hardness: v / 100 }))}
            {row('Spacing:', Math.round(b.spacing * 100), 1, 1000, '%', (v) => actions.adjustBrush({ spacing: v / 100 }))}
          </>
        ) : section === 'dynamics' ? (
          <>
            {row('Size Jitter:', Math.round(b.sizeJitter * 100), 0, 100, '%', (v) => actions.adjustBrush({ sizeJitter: v / 100, dynamics: true }))}
            {row('Minimum Diameter:', Math.round(b.minDiameter * 100), 0, 100, '%', (v) => actions.adjustBrush({ minDiameter: v / 100, dynamics: true }))}
            {row('Angle Jitter:', Math.round(b.angleJitter * 100), 0, 100, '%', (v) => actions.adjustBrush({ angleJitter: v / 100, dynamics: true }))}
            {row('Roundness Jitter:', Math.round(b.roundnessJitter * 100), 0, 100, '%', (v) => actions.adjustBrush({ roundnessJitter: v / 100, dynamics: true }))}
            {row('Minimum Roundness:', Math.round(b.minRoundness * 100), 1, 100, '%', (v) => actions.adjustBrush({ minRoundness: v / 100, dynamics: true }))}
          </>
        ) : section === 'transfer' ? (
          <>{row('Flow Jitter:', Math.round(b.flowJitter * 100), 0, 100, '%', (v) => actions.adjustBrush({ flowJitter: v / 100, transfer: true }))}</>
        ) : (
          <>
            {row('Scatter:', Math.round(b.scatter * 100), 0, 1000, '%', (v) => actions.adjustBrush({ scatter: v / 100, scattering: true }))}
            <Check label="Both Axes" checked={b.bothAxes} onChange={(bothAxes) => actions.adjustBrush({ bothAxes, scattering: true })} />
            {row('Count:', b.count, 1, 16, '', (count) => actions.adjustBrush({ count, scattering: true }))}
            {row('Count Jitter:', Math.round(b.countJitter * 100), 0, 100, '%', (v) => actions.adjustBrush({ countJitter: v / 100, scattering: true }))}
          </>
        )}
      </div>
      <StrokePreview />
    </div>
  )
}

export function BrushSettingsPanel() {
  return <Panel id="brushSettings" tabs={['Brush Settings']} pages={[<BrushSettingsPage key="b" />]} />
}
