import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { useApp, type BrushSettings } from '../core/store.ts'
import { jitterColor } from '../tools/colorDynamics.ts'
import { type AngleControl, DabPath, DabShaper, type DynControl, type DynTarget, ScatterDabs, SHAPE_STRIDE, hasDynamics, seeded } from '../tools/dabs.ts'
import { tipPixels } from './options/BrushPicker.tsx'
import { Check, Dropdown, Field, ImageCanvas, NumberField, Panel, Slider } from './widgets.tsx'

const PREVIEW_W = 260
const PREVIEW_H = 70

type Section = 'tip' | 'dynamics' | 'scatter' | 'color' | 'transfer'

const CONTROLS: readonly { id: DynControl; label: string; group?: number }[] = [
  { id: 'off', label: 'Off', group: 0 },
  { id: 'fade', label: 'Fade', group: 1 },
  { id: 'pressure', label: 'Pen Pressure', group: 1 },
  { id: 'tilt', label: 'Pen Tilt', group: 1 },
]

const ANGLE_CONTROLS: readonly { id: AngleControl; label: string; group?: number }[] = [
  ...CONTROLS,
  { id: 'initial', label: 'Initial Direction', group: 2 },
  { id: 'direction', label: 'Direction', group: 2 },
]

function StrokePreview() {
  const key = useApp((s) => (s.tool === 'eraser' ? 'eraser' : 'brush'))
  const b = useApp((s) => s[key])
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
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
    const shaper = hasDynamics(b) ? new DabShaper(b, seeded(11), size) : null
    const path = new DabPath(size * b.roundness, b.spacing, shaper && !b.scattering ? shaper.sizeScale.bind(shaper) : null)
    const scatter = b.scattering ? new ScatterDabs(size, b, seeded(7)) : null
    const dabs: number[] = []
    const shapes: number[] = []
    for (let i = 0; i <= 120; i++) {
      const t = i / 120
      const x = 16 + t * (PREVIEW_W - 32)
      const y = PREVIEW_H / 2 + Math.sin(t * Math.PI * 2) * (PREVIEW_H / 2 - 16)
      const added = path.add(x, y, { pressure: Math.sin(t * Math.PI), tiltX: 60 * Math.cos(t * Math.PI), tiltY: 0 })
      const placed = scatter ? scatter.apply(added, path.recent) : added
      dabs.push(...placed)
      if (shaper) shapes.push(...shaper.apply(placed, scatter ? scatter.recent : path.recent))
    }
    const [cr, cg, cb] = b.colorDynamics ? jitterColor(fg, bg, b, seeded(3)) : fg
    const r = size / 2
    for (let i = 0; i + 1 < dabs.length; i += 2) {
      const k = (i / 2) * SHAPE_STRIDE
      const sh = shaper ? shapes.slice(k, k + SHAPE_STRIDE) : [1, 1, 0, 1, 1]
      const rr = r * sh[0]!
      ctx.save()
      ctx.translate(dabs[i]!, dabs[i + 1]!)
      ctx.rotate((-(b.angle + sh[2]!) * Math.PI) / 180)
      ctx.scale(1, b.roundness * sh[3]!)
      const g = ctx.createRadialGradient(0, 0, rr * b.hardness, 0, 0, rr)
      g.addColorStop(0, `rgba(${cr},${cg},${cb},${b.flow * sh[1]! * sh[4]!})`)
      g.addColorStop(1, `rgba(${cr},${cg},${cb},0)`)
      ctx.fillStyle = g
      ctx.beginPath()
      ctx.arc(0, 0, rr, 0, Math.PI * 2)
      ctx.fill()
      ctx.restore()
    }
  }, [JSON.stringify(b), fg.join(), bg.join()])
  return <canvas ref={ref} className="brush-stroke-preview" style={{ width: PREVIEW_W, height: PREVIEW_H }} aria-label="Stroke preview" />
}

function SectionTab({ id, label, current, enabled, onPick }: { id: Section; label: string; current: Section; enabled?: keyof BrushSettings; onPick: (s: Section) => void }) {
  const b = useApp((s) => (s.tool === 'eraser' ? s.eraser : s.brush))
  return (
    <span className={current === id ? 'brush-section active' : 'brush-section'} role="tab" aria-selected={current === id} onPointerUp={() => onPick(id)}>
      {enabled ? <Check label="" checked={b[enabled] as boolean} onChange={(v) => actions.adjustBrush({ [enabled]: v })} /> : <span className="brush-section-pad" />}
      {label}
    </span>
  )
}

function BrushSettingsPage() {
  const key = useApp((s) => (s.tool === 'eraser' ? 'eraser' : 'brush'))
  const b = useApp((s) => s[key])
  const penSeen = useApp((s) => s.penSeen)
  const [section, setSection] = useState<Section>('tip')
  const row = (label: string, value: number, min: number, max: number, unit: string, set: (v: number) => void, name?: string) => (
    <Field label={label} {...(name ? { name } : {})}>
      <Slider value={value} min={min} max={max} format={(v) => `${v}${unit}`} onChange={set} width={104} />
    </Field>
  )
  const pct = (label: string, value: number, apply: (v: number) => Partial<BrushSettings>, min = 0, name?: string) =>
    row(label, Math.round(value * 100), min, 100, '%', (v) => actions.adjustBrush(apply(v / 100)), name)
  const control = <C extends AngleControl>(target: DynTarget, value: C, options: readonly { id: C; label: string; group?: number }[], apply: (c: C) => Partial<BrushSettings>) => (
    <Field label="Control:">
      <span className="brush-control">
        <Dropdown value={value} options={options} onChange={(c) => actions.adjustBrush(apply(c))} width={118} />
        {value === 'fade' ? (
          <NumberField label="Fade steps" value={b.fadeSteps[target]} min={1} max={9999} onChange={(v) => actions.adjustBrush({ fadeSteps: { ...b.fadeSteps, [target]: v } })} />
        ) : null}
        {(value === 'pressure' || value === 'tilt') && !penSeen ? (
          <span className="brush-pen-warning" role="img" aria-label="No pen seen yet" title="No pen has been used yet; a mouse paints at full pressure and no tilt.">
            ⚠
          </span>
        ) : null}
      </span>
    </Field>
  )
  return (
    <div className="brush-settings">
      <div className="brush-sections" role="tablist" aria-label="Brush settings">
        <SectionTab id="tip" label="Brush Tip Shape" current={section} onPick={setSection} />
        <SectionTab id="dynamics" label="Shape Dynamics" enabled="dynamics" current={section} onPick={setSection} />
        <SectionTab id="scatter" label="Scattering" enabled="scattering" current={section} onPick={setSection} />
        <SectionTab id="color" label="Color Dynamics" enabled="colorDynamics" current={section} onPick={setSection} />
        <SectionTab id="transfer" label="Transfer" enabled="transfer" current={section} onPick={setSection} />
      </div>
      <div className="brush-controls rows" role="tabpanel">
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
            {pct('Size Jitter:', b.sizeJitter, (v) => ({ sizeJitter: v, dynamics: true }))}
            {control('size', b.sizeControl, CONTROLS, (sizeControl) => ({ sizeControl, dynamics: true }))}
            {pct('Minimum Diameter:', b.minDiameter, (v) => ({ minDiameter: v, dynamics: true }))}
            <div className="brush-rule" />
            {pct('Angle Jitter:', b.angleJitter, (v) => ({ angleJitter: v, dynamics: true }))}
            {control('angle', b.angleControl, ANGLE_CONTROLS, (angleControl) => ({ angleControl, dynamics: true }))}
            <div className="brush-rule" />
            {pct('Roundness Jitter:', b.roundnessJitter, (v) => ({ roundnessJitter: v, dynamics: true }))}
            {control('roundness', b.roundnessControl, CONTROLS, (roundnessControl) => ({ roundnessControl, dynamics: true }))}
            {pct('Minimum Roundness:', b.minRoundness, (v) => ({ minRoundness: v, dynamics: true }), 1)}
          </>
        ) : section === 'color' ? (
          <>
            <div className="brush-caption" title="Per-tip color needs a color stroke buffer; this build varies the color once per stroke.">
              <Check label="Apply Per Tip" checked={false} disabled />
            </div>
            <div className="brush-caption" aria-hidden="true">
              Foreground/Background Jitter
            </div>
            {pct('', b.fgBgJitter, (v) => ({ fgBgJitter: v, colorDynamics: true }), 0, 'Foreground/Background Jitter')}
            <div className="brush-rule" />
            {pct('Hue Jitter:', b.hueJitter, (v) => ({ hueJitter: v, colorDynamics: true }))}
            {pct('Saturation Jitter:', b.saturationJitter, (v) => ({ saturationJitter: v, colorDynamics: true }))}
            {pct('Brightness Jitter:', b.brightnessJitter, (v) => ({ brightnessJitter: v, colorDynamics: true }))}
            {row('Purity:', Math.round(b.purity * 100), -100, 100, '%', (v) => actions.adjustBrush({ purity: v / 100, colorDynamics: true }))}
          </>
        ) : section === 'transfer' ? (
          <>
            {pct('Opacity Jitter:', b.opacityJitter, (v) => ({ opacityJitter: v, transfer: true }))}
            {control('opacity', b.opacityControl, CONTROLS, (opacityControl) => ({ opacityControl, transfer: true }))}
            {pct('Minimum:', b.minOpacity, (v) => ({ minOpacity: v, transfer: true }))}
            <div className="brush-rule" />
            {pct('Flow Jitter:', b.flowJitter, (v) => ({ flowJitter: v, transfer: true }))}
            {control('flow', b.flowControl, CONTROLS, (flowControl) => ({ flowControl, transfer: true }))}
            {pct('Minimum:', b.minFlow, (v) => ({ minFlow: v, transfer: true }))}
          </>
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
