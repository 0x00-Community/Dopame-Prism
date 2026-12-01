import { DUAL_MODES } from '../../paint/dualBrush.ts'
import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useApp, type BrushSettings } from '../../state/store.ts'
import type { AngleControl, DynControl, DynTarget } from '../../paint/dabs.ts'
import { BrushesPage } from './brushes.tsx'
import { BrushStroke, tipPixels } from '../widgets/brushStroke.tsx'
import { patternThumb } from '../../model/patterns.ts'
import { Check, Dropdown, Field, ImageCanvas, NumberField, Panel, Slider } from '../widgets/widgets.tsx'

const PREVIEW_W = 260
const PREVIEW_H = 70

type Section = 'tip' | 'dynamics' | 'scatter' | 'texture' | 'dual' | 'color' | 'transfer' | 'pose'

const CONTROLS: readonly { id: DynControl; label: string; group?: number }[] = [
  { id: 'off', label: 'Off', group: 0 },
  { id: 'fade', label: 'Fade', group: 1 },
  { id: 'pressure', label: 'Pen Pressure', group: 1 },
  { id: 'tilt', label: 'Pen Tilt', group: 1 },
]

const ANGLE_CONTROLS: readonly { id: AngleControl; label: string; group?: number }[] = [
  ...CONTROLS,
  { id: 'rotation', label: 'Rotation', group: 1 },
  { id: 'initial', label: 'Initial Direction', group: 2 },
  { id: 'direction', label: 'Direction', group: 2 },
]

function StrokePreview() {
  const key = useApp((s) => (s.tool === 'eraser' ? 'eraser' : 'brush'))
  const b = useApp((s) => s[key])
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  return (
    <span role="img" aria-label="Stroke preview" className="brush-stroke-wrap">
      <BrushStroke settings={b} width={PREVIEW_W} height={PREVIEW_H} maxSize={14} fg={fg} bg={bg} className="brush-stroke-preview" />
    </span>
  )
}

function TipChooser({ current, onPick }: { current: string | null; onPick: (tip: string | null) => void }) {
  const tips = useApp((s) => s.brushTips)
  const round = { hardness: 0.8, angle: 0, roundness: 1 }
  const choice = (id: string | null, name: string, pixels: Uint8ClampedArray) => (
    <span
      key={id ?? 'round'}
      className={current === id ? 'brush-tip-choice active' : 'brush-tip-choice'}
      role="option"
      aria-selected={current === id}
      aria-label={name}
      title={name}
      onPointerUp={() => onPick(id)}
    >
      <ImageCanvas width={40} height={40} data={pixels} />
    </span>
  )
  return (
    <div className="brush-tip-grid" role="listbox" aria-label="Brush tips">
      {choice(null, 'Round', tipPixels(40, round))}
      {tips.map((t) => choice(t.id, t.name, tipPixels(40, { ...round, tip: t.id })))}
    </div>
  )
}

function DualControls() {
  const key = useApp((s) => (s.tool === 'eraser' ? 'eraser' : 'brush'))
  const b = useApp((s) => s[key])
  const set = (patch: Partial<BrushSettings>) => actions.adjustBrush({ ...patch, dualBrush: true })
  const row = (label: string, value: number, min: number, max: number, unit: string, apply: (v: number) => void) => (
    <Field label={label}>
      <Slider value={value} min={min} max={max} format={(v) => `${v}${unit}`} onChange={apply} width={104} />
    </Field>
  )
  return (
    <>
      <Field label="Mode:">
        <Dropdown value={b.dualMode} options={DUAL_MODES} onChange={(dualMode) => set({ dualMode })} width={118} />
      </Field>
      <TipChooser current={b.dualTip} onPick={(dualTip) => set({ dualTip })} />
      {row('Size:', b.dualSize, 1, 500, ' px', (dualSize) => set({ dualSize }))}
      {row('Spacing:', Math.round(b.dualSpacing * 100), 1, 1000, '%', (v) => set({ dualSpacing: v / 100 }))}
      <div className="brush-rule" />
      {row('Scatter:', Math.round(b.dualScatter * 100), 0, 1000, '%', (v) => set({ dualScatter: v / 100 }))}
      <div className="brush-caption">
        <Check label="Both Axes" checked={b.dualBothAxes} onChange={(dualBothAxes) => set({ dualBothAxes })} />
      </div>
      {row('Count:', b.dualCount, 1, 16, '', (dualCount) => set({ dualCount }))}
    </>
  )
}

function TextureControls() {
  const key = useApp((s) => (s.tool === 'eraser' ? 'eraser' : 'brush'))
  const b = useApp((s) => s[key])
  const patterns = useApp((s) => s.patterns)
  const set = (patch: Partial<BrushSettings>) => actions.adjustBrush({ ...patch, texture: true })
  const row = (label: string, value: number, min: number, max: number, unit: string, apply: (v: number) => void) => (
    <Field label={label}>
      <Slider value={value} min={min} max={max} format={(v) => `${v}${unit}`} onChange={apply} width={104} />
    </Field>
  )
  return (
    <>
      <div className="brush-tip-grid" role="listbox" aria-label="Texture patterns">
        {patterns.map((p) => (
          <span
            key={p.id}
            className={b.texturePattern === p.id ? 'brush-tip-choice active' : 'brush-tip-choice'}
            role="option"
            aria-selected={b.texturePattern === p.id}
            aria-label={p.name}
            title={p.name}
            onPointerUp={() => set({ texturePattern: p.id })}
          >
            <ImageCanvas width={32} height={32} data={patternThumb(p, 32)} />
          </span>
        ))}
      </div>
      <div className="brush-caption">
        <Check label="Invert" checked={b.textureInvert} onChange={(textureInvert) => set({ textureInvert })} />
      </div>
      {row('Scale:', Math.round(b.textureScale * 100), 1, 1000, '%', (v) => set({ textureScale: v / 100 }))}
      {row('Brightness:', b.textureBrightness, -150, 150, '', (textureBrightness) => set({ textureBrightness }))}
      {row('Contrast:', b.textureContrast, -50, 100, '', (textureContrast) => set({ textureContrast }))}
      <div className="brush-rule" />
      <div className="brush-caption">
        <Check label="Texture Each Tip" checked={b.textureEachTip} onChange={(textureEachTip) => set({ textureEachTip })} />
      </div>
      <Field label="Mode:">
        <Dropdown
          value={b.textureMode}
          options={[
            { id: 'multiply', label: 'Multiply' },
            { id: 'subtract', label: 'Subtract' },
          ]}
          onChange={(textureMode) => set({ textureMode })}
          width={118}
        />
      </Field>
      {row('Depth:', Math.round(b.textureDepth * 100), 0, 100, '%', (v) => set({ textureDepth: v / 100 }))}
    </>
  )
}

function SectionTab({
  id,
  label,
  current,
  enabled,
  onPick,
}: {
  id: Section
  label: string
  current: Section
  enabled?: keyof BrushSettings
  onPick: (s: Section) => void
}) {
  const b = useApp((s) => (s.tool === 'eraser' ? s.eraser : s.brush))
  return (
    <span className={current === id ? 'brush-section active' : 'brush-section'} role="tab" aria-selected={current === id} onPointerUp={() => onPick(id)}>
      {enabled ? (
        <Check label="" checked={b[enabled] as boolean} onChange={(v) => actions.adjustBrush({ [enabled]: v })} />
      ) : (
        <span className="brush-section-pad" />
      )}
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
  const control = <C extends AngleControl>(
    target: DynTarget,
    value: C,
    options: readonly { id: C; label: string; group?: number }[],
    apply: (c: C) => Partial<BrushSettings>,
  ) => (
    <Field label="Control:">
      <span className="brush-control">
        <Dropdown value={value} options={options} onChange={(c) => actions.adjustBrush(apply(c))} width={118} />
        {value === 'fade' ? (
          <NumberField
            label="Fade steps"
            value={b.fadeSteps[target]}
            min={1}
            max={9999}
            onChange={(v) => actions.adjustBrush({ fadeSteps: { ...b.fadeSteps, [target]: v } })}
          />
        ) : null}
        {(value === 'pressure' || value === 'tilt' || value === 'rotation') && !penSeen ? (
          <span
            className="brush-pen-warning"
            role="img"
            aria-label="No pen seen yet"
            title="No pen has been used yet; a mouse paints at full pressure and no tilt."
          >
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
        <SectionTab id="texture" label="Texture" enabled="texture" current={section} onPick={setSection} />
        <SectionTab id="dual" label="Dual Brush" enabled="dualBrush" current={section} onPick={setSection} />
        <SectionTab id="color" label="Color Dynamics" enabled="colorDynamics" current={section} onPick={setSection} />
        <SectionTab id="transfer" label="Transfer" enabled="transfer" current={section} onPick={setSection} />
        <SectionTab id="pose" label="Brush Pose" enabled="pose" current={section} onPick={setSection} />
        <div className="brush-option-rule" />
        <span className="brush-section brush-option">
          <Check label="Noise" checked={b.noise} onChange={(noise) => actions.adjustBrush({ noise })} />
        </span>
        <span className="brush-section brush-option">
          <Check label="Wet Edges" checked={b.wetEdges ?? false} onChange={(wetEdges) => actions.adjustBrush({ wetEdges })} />
        </span>
        <span className="brush-section brush-option">
          <Check label="Build-up" checked={b.airbrush} onChange={(airbrush) => actions.adjustBrush({ airbrush })} />
        </span>

      </div>
      <div className="brush-controls rows" role="tabpanel">
        {section === 'tip' ? (
          <>
            <TipChooser current={b.tip} onPick={(tip) => actions.adjustBrush({ tip })} />
            {row('Size:', b.size, 1, 500, ' px', (size) => actions.adjustBrush({ size }))}
            <div className="brush-flips">
              <Check label="Flip X" checked={b.flipX} onChange={(flipX) => actions.adjustBrush({ flipX })} />
              <Check label="Flip Y" checked={b.flipY} onChange={(flipY) => actions.adjustBrush({ flipY })} />
            </div>
            {row('Angle:', b.angle, -180, 180, '°', (angle) => actions.adjustBrush({ angle }))}
            {row('Roundness:', Math.round(b.roundness * 100), 1, 100, '%', (v) => actions.adjustBrush({ roundness: v / 100 }))}
            {b.tip ? null : row('Hardness:', Math.round(b.hardness * 100), 0, 100, '%', (v) => actions.adjustBrush({ hardness: v / 100 }))}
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
            <div className="brush-flips">
              <Check label="Flip X Jitter" checked={b.flipXJitter} onChange={(flipXJitter) => actions.adjustBrush({ flipXJitter, dynamics: true })} />
              <Check label="Flip Y Jitter" checked={b.flipYJitter} onChange={(flipYJitter) => actions.adjustBrush({ flipYJitter, dynamics: true })} />
            </div>
          </>
        ) : section === 'color' ? (
          <>
            <div className="brush-caption">
              <Check label="Apply Per Tip" checked={b.colorPerTip} onChange={(colorPerTip) => actions.adjustBrush({ colorPerTip, colorDynamics: true })} />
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
        ) : section === 'texture' ? (
          <TextureControls />
        ) : section === 'dual' ? (
          <DualControls />
        ) : section === 'pose' ? (
          <>
            {row('Tilt X:', b.poseTiltX, -100, 100, '%', (poseTiltX) => actions.adjustBrush({ poseTiltX, pose: true }))}
            {row('Tilt Y:', b.poseTiltY, -100, 100, '%', (poseTiltY) => actions.adjustBrush({ poseTiltY, pose: true }))}
            <div className="brush-caption">
              <Check label="Override Tilt" checked={b.poseOverrideTilt} onChange={(poseOverrideTilt) => actions.adjustBrush({ poseOverrideTilt, pose: true })} />
            </div>
            <div className="brush-rule" />
            {row('Rotation:', b.poseRotation, 0, 360, '°', (poseRotation) => actions.adjustBrush({ poseRotation, pose: true }))}
            <div className="brush-caption">
              <Check
                label="Override Rotation"
                checked={b.poseOverrideRotation}
                onChange={(poseOverrideRotation) => actions.adjustBrush({ poseOverrideRotation, pose: true })}
              />
            </div>
            <div className="brush-rule" />
            {row('Pressure:', Math.round(b.posePressure * 100), 1, 100, '%', (v) => actions.adjustBrush({ posePressure: v / 100, pose: true }))}
            <div className="brush-caption">
              <Check
                label="Override Pressure"
                checked={b.poseOverridePressure}
                onChange={(poseOverridePressure) => actions.adjustBrush({ poseOverridePressure, pose: true })}
              />
            </div>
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
  return <Panel id="brushSettings" tabs={['Brush Settings', 'Brushes']} pages={[<BrushSettingsPage key="b" />, <BrushesPage key="p" />]} />
}
