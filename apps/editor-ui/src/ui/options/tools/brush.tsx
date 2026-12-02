import { useLayoutEffect } from 'react'
import * as actions from '../../../actions/index.ts'
import type { ReplaceMode } from '../../../model/ops.ts'
import { BLEND_MODES } from '../../../model/types.ts'
import { SYMMETRY_TOOLS } from '../../../paint/symmetry.ts'
import { store, useApp, type ColorReplaceSettings, type PaintMode } from '../../../state/store.ts'
import { Check, Dropdown, Field, Icon, NumberField, Slider } from '../../widgets/widgets.tsx'
import { BrushPicker } from '../brushPicker.tsx'
import { SmoothingMenu } from '../smoothingMenu.tsx'
import { SymmetryMenu } from '../symmetryMenu.tsx'
import type { ToolOptionsProps } from './common.tsx'

const PAINT_MODES: readonly { id: PaintMode; label: string; group?: number }[] = [
  ...BLEND_MODES.filter((m) => m.group === 0),
  { id: 'behind', label: 'Behind', group: 0 },
  { id: 'clear', label: 'Clear', group: 0 },
  ...BLEND_MODES.filter((m) => m.group !== 0),
]

function PressureToggle({ icon, on, label, onChange }: { icon: 'pressureOpacity' | 'pressureSize'; on: boolean; label: string; onChange: (v: boolean) => void }) {
  return (
    <button className={on ? 'icon-button on' : 'icon-button'} title={`${label} (when off, Brush Settings controls pressure)`} aria-label={label} aria-pressed={on} onClick={() => onChange(!on)}>
      <Icon name={icon} size={15} />
    </button>
  )
}

export function BrushOptions({ tool, onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const brush = useApp((s) => (s.tool === 'eraser' || s.tool === 'backgroundEraser' ? s.eraser : s.brush))
  const spot = useApp((s) => s.spot)
  const cloneAligned = useApp((s) => s.cloneAligned)
  const cloneSource = useApp((s) => s.cloneSource)
  const eraserMode = useApp((s) => s.eraserMode)
  const pencilAutoErase = useApp((s) => s.pencilAutoErase)
  const eraseToHistory = useApp((s) => s.eraseToHistory)
  return (
    <>
      <BrushPicker brush={brush} />
      <span className="options-divider" />
      {tool === 'colorReplace' ? (
        <ColorReplaceOptions />
      ) : tool === 'brush' || tool === 'pencil' ? (
        <Field label="Mode:">
          <Dropdown<PaintMode>
            value={brush.paintMode}
            options={PAINT_MODES}
            width={120}
            onChange={(paintMode) => actions.adjustBrush({ paintMode })}
          />
        </Field>
      ) : tool === 'eraser' ? (
        <Field label="Mode:">
          <Dropdown<'brush' | 'pencil'>
            value={eraserMode}
            options={[
              { id: 'brush', label: 'Brush' },
              { id: 'pencil', label: 'Pencil' },
            ]}
            width={90}
            onChange={(eraserMode) => store.set({ eraserMode })}
          />
        </Field>
      ) : null}
      <Field label="Opacity:">
        <Slider value={Math.round(brush.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ opacity: v / 100 })} width={90} />
      </Field>
      {tool !== 'colorReplace' ? (
        <PressureToggle
          icon="pressureOpacity"
          on={brush.pressureOpacity}
          label="Always use pressure for opacity"
          onChange={(pressureOpacity) => actions.adjustBrush({ pressureOpacity })}
        />
      ) : null}
      {tool !== 'pencil' && tool !== 'colorReplace' ? (
        <Field label="Flow:">
          <Slider value={Math.round(brush.flow * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ flow: v / 100 })} width={90} />
        </Field>
      ) : null}
      {tool !== 'pencil' && tool !== 'colorReplace' && tool !== 'healing' && tool !== 'spotHealing' && !(tool === 'eraser' && eraserMode === 'pencil') ? (
        <button
          className={brush.airbrush ? 'icon-button on' : 'icon-button'}
          title="Enable airbrush-style build-up effects"
          aria-label="Airbrush"
          aria-pressed={brush.airbrush}
          onClick={() => actions.adjustBrush({ airbrush: !brush.airbrush })}
        >
          <Icon name="airbrush" size={15} />
        </button>
      ) : null}
      <Field label="Smoothing:">
        <Slider value={Math.round(brush.smoothing * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ smoothing: v / 100 })} width={70} />
      </Field>
      <SmoothingMenu brush={brush} />
      {tool !== 'pencil' ? (
        <Field label="∠">
          <NumberField value={Math.round(brush.angle)} min={-180} max={180} unit="°" onChange={(angle) => actions.adjustBrush({ angle })} />
        </Field>
      ) : null}
      {tool === 'pencil' ? <Check label="Auto Erase" checked={pencilAutoErase} onChange={(v) => store.set({ pencilAutoErase: v })} /> : null}
      {tool === 'eraser' ? <Check label="Erase to History" checked={eraseToHistory} onChange={(v) => store.set({ eraseToHistory: v })} /> : null}
      <PressureToggle icon="pressureSize" on={brush.pressureSize} label="Always use pressure for size" onChange={(pressureSize) => actions.adjustBrush({ pressureSize })} />
      {SYMMETRY_TOOLS.includes(tool) ? <SymmetryMenu /> : null}
      {tool === 'patternStamp' ? <PatternStampOptions /> : null}
      {tool === 'spotHealing' ? (
        <>
          <span className="options-divider" />
          <Field label="Type:">
            <Check label="Content-Aware" checked={spot.type === 'content_aware'} onChange={() => store.set((s) => ({ spot: { ...s.spot, type: 'content_aware' } }))} />
            <Check label="Create Texture" checked={spot.type === 'texture'} onChange={() => store.set((s) => ({ spot: { ...s.spot, type: 'texture' } }))} />
            <Check label="Proximity Match" checked={spot.type === 'proximity'} onChange={() => store.set((s) => ({ spot: { ...s.spot, type: 'proximity' } }))} />
          </Field>
          <Check label="Sample All Layers" checked={spot.sampleAll} onChange={(sampleAll) => store.set((s) => ({ spot: { ...s.spot, sampleAll } }))} />
        </>
      ) : null}
      {tool === 'cloneStamp' || tool === 'healing' ? (
        <>
          <span className="options-divider" />
          <Check label="Aligned" checked={cloneAligned} onChange={(v) => store.set({ cloneAligned: v, cloneOffset: null })} />
          <span className="options-note muted">{cloneSource ? `Source ${Math.round(cloneSource.x)}, ${Math.round(cloneSource.y)}` : '⌥-click to define a source point'}</span>
        </>
      ) : null}
    </>
  )
}

function ColorReplaceOptions() {
  const cr = useApp((s) => s.colorReplace)
  const set = (patch: Partial<ColorReplaceSettings>) => store.set((s) => ({ colorReplace: { ...s.colorReplace, ...patch } }))
  return (
    <>
      <Field label="Mode:">
        <Dropdown<ReplaceMode>
          value={cr.mode}
          options={[
            { id: 'hue', label: 'Hue' },
            { id: 'saturation', label: 'Saturation' },
            { id: 'color', label: 'Color' },
            { id: 'luminosity', label: 'Luminosity' },
          ]}
          width={110}
          onChange={(mode) => set({ mode })}
        />
      </Field>
      <Field label="Sampling:">
        <Dropdown<ColorReplaceSettings['sampling']>
          value={cr.sampling}
          options={[
            { id: 'continuous', label: 'Continuous' },
            { id: 'once', label: 'Once' },
            { id: 'swatch', label: 'Background Swatch' },
          ]}
          width={150}
          onChange={(sampling) => set({ sampling })}
        />
      </Field>
      <Field label="Limits:">
        <Dropdown<ColorReplaceSettings['limits']>
          value={cr.limits}
          options={[
            { id: 'contiguous', label: 'Contiguous' },
            { id: 'discontiguous', label: 'Discontiguous' },
          ]}
          width={130}
          onChange={(limits) => set({ limits })}
        />
      </Field>
      <Field label="Tolerance:">
        <Slider value={cr.tolerance} min={1} max={100} format={(v) => `${v}%`} onChange={(tolerance) => set({ tolerance })} width={90} />
      </Field>
    </>
  )
}

function PatternStampOptions() {
  const patterns = useApp((s) => s.patterns)
  const ps = useApp((s) => s.patternStamp)
  const current = patterns.find((p) => p.id === ps.patternId) ?? patterns[0]
  return (
    <>
      <span className="options-divider" />
      <Field label="Pattern:">
        <Dropdown<string>
          value={current?.id ?? ''}
          options={patterns.map((p) => ({ id: p.id, label: p.name }))}
          width={150}
          onChange={(patternId) => store.set((s) => ({ patternStamp: { ...s.patternStamp, patternId } }))}
        />
      </Field>
      <Check label="Aligned" checked={ps.aligned} onChange={(aligned) => store.set((s) => ({ patternStamp: { ...s.patternStamp, aligned } }))} />
    </>
  )
}
