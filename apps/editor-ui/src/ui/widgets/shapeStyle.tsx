import { useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { rgbToHex } from '../../model/color.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import type { Rgb3, ShapeSpecWire, ShapeStrokeWire } from '../../model/types.ts'
import { SWATCH_GROUPS } from '../panels/color.tsx'
import { Popover } from './popover.tsx'
import { Dropdown, Field, NumberField } from './widgets.tsx'

const ALIGNS = [
  { id: 'inside', label: 'Inside' },
  { id: 'center', label: 'Center' },
  { id: 'outside', label: 'Outside' },
] as const

const CAPS = [
  { id: 'butt', label: 'Butt' },
  { id: 'round', label: 'Round' },
  { id: 'square', label: 'Square' },
] as const

const JOINS = [
  { id: 'miter', label: 'Miter' },
  { id: 'round', label: 'Round' },
  { id: 'bevel', label: 'Bevel' },
] as const

type StrokeStyle = Pick<ShapeStrokeWire, 'dash' | 'cap'>

const STROKE_PRESETS: ReadonlyArray<{ readonly label: string; readonly style: StrokeStyle }> = [
  { label: 'Solid', style: {} },
  { label: 'Dashed', style: { dash: [4, 2] } },
  { label: 'Dotted', style: { dash: [0, 2], cap: 'round' } },
]

function samePreset(stroke: ShapeStrokeWire, style: StrokeStyle): boolean {
  return JSON.stringify(stroke.dash ?? []) === JSON.stringify(style.dash ?? []) && (stroke.cap ?? 'butt') === (style.cap ?? 'butt')
}

function StrokeLine({ stroke, width = 64 }: { stroke: StrokeStyle; width?: number }) {
  const w = 3
  const dash = stroke.dash?.length ? stroke.dash.map((d) => Math.max(d * w, stroke.cap === 'round' && d === 0 ? 0.01 : 0)).join(' ') : undefined
  return (
    <svg width={width} height={10} viewBox={`0 0 ${width} 10`} aria-hidden="true">
      <line x1={4} y1={5} x2={width - 4} y2={5} stroke="currentColor" strokeWidth={w} strokeLinecap={stroke.cap ?? 'butt'} strokeDasharray={dash} />
    </svg>
  )
}

function StrokeOptions({ stroke, onChange }: { stroke: ShapeStrokeWire; onChange: (s: ShapeStrokeWire) => void }) {
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLButtonElement>(null)
  const dash = stroke.dash ?? []
  const setDash = (i: number, v: number) => {
    const next = [...(dash.length ? dash : [4, 2])]
    next[i] = v
    onChange({ ...stroke, dash: next })
  }
  return (
    <>
      <button ref={ref} className={open ? 'stroke-type open' : 'stroke-type'} title="Set shape stroke type" onPointerDown={(e) => { e.preventDefault(); setOpen(!open) }}>
        <StrokeLine stroke={stroke} width={44} />
      </button>
      {open ? (
        <Popover anchor={ref} gap={4} onClose={() => setOpen(false)} className="stroke-options">
          <div className="stroke-options-title">Stroke Options</div>
          <div className="stroke-presets">
            {STROKE_PRESETS.map((p) => (
              <div
                key={p.label}
                className={samePreset(stroke, p.style) ? 'stroke-preset active' : 'stroke-preset'}
                onPointerUp={() => onChange({ width: stroke.width, color: stroke.color, align: stroke.align, ...(stroke.join ? { join: stroke.join } : {}), ...p.style })}
              >
                <StrokeLine stroke={p.style} width={120} />
                <span>{p.label}</span>
              </div>
            ))}
          </div>
          <div className="rows">
            <Field label="Align:">
              <Dropdown<ShapeStrokeWire['align']> value={stroke.align} options={ALIGNS} width={96} onChange={(align) => onChange({ ...stroke, align })} />
            </Field>
            <Field label="Caps:">
              <Dropdown<NonNullable<ShapeStrokeWire['cap']>> value={stroke.cap ?? 'butt'} options={CAPS} width={96} onChange={(cap) => onChange({ ...stroke, cap })} />
            </Field>
            <Field label="Corners:">
              <Dropdown<NonNullable<ShapeStrokeWire['join']>> value={stroke.join ?? 'miter'} options={JOINS} width={96} onChange={(join) => onChange({ ...stroke, join })} />
            </Field>
            <Field label="Dash:">
              <NumberField value={dash[0] ?? 4} min={0} max={1000} step={0.1} format={(v) => String(+v.toFixed(1))} onChange={(v) => setDash(0, v)} />
            </Field>
            <Field label="Gap:">
              <NumberField value={dash[1] ?? 2} min={0} max={1000} step={0.1} format={(v) => String(+v.toFixed(1))} onChange={(v) => setDash(1, v)} />
            </Field>
          </div>
        </Popover>
      ) : null}
    </>
  )
}

export function ColorChoice({ value, allowNone, title, onChange }: { value: Rgb3 | null; allowNone: boolean; title: string; onChange: (v: Rgb3 | null) => void }) {
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLSpanElement>(null)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const [hex, setHex] = useState('')
  const pick = (v: Rgb3 | null) => {
    setOpen(false)
    onChange(v)
  }
  const chip = (c: Rgb3, label: string) => (
    <span key={label} className="color-choice-chip" title={label} style={{ background: rgbToHex(c) }} onPointerUp={() => pick(c)} />
  )
  return (
    <>
      <span ref={ref} className={value ? 'color-choice' : 'color-choice none'} title={title} style={value ? { background: rgbToHex(value) } : undefined} onPointerDown={() => setOpen(!open)} />
      {open ? (
        <Popover anchor={ref} gap={4} onClose={() => setOpen(false)} className="color-choice-pop">
          <div className="color-choice-row">
            {allowNone ? <span className="color-choice-chip none" title="None" onPointerUp={() => pick(null)} /> : null}
            {chip([fg[0], fg[1], fg[2]], 'Foreground color')}
            {chip([bg[0], bg[1], bg[2]], 'Background color')}
            <input
              className="color-choice-hex"
              placeholder={value ? rgbToHex(value) : '#rrggbb'}
              value={hex}
              onChange={(e) => setHex(e.target.value)}
              onKeyDown={(e) => {
                e.stopPropagation()
                const m = /^#?([0-9a-f]{6})$/i.exec(hex.trim())
                if (e.key === 'Enter' && m) {
                  const n = parseInt(m[1]!, 16)
                  pick([(n >> 16) & 255, (n >> 8) & 255, n & 255])
                }
              }}
            />
          </div>
          {SWATCH_GROUPS.map((g) => (
            <div key={g.name} className="color-choice-grid">
              {g.colors.map((c) => chip([c[0], c[1], c[2]], rgbToHex(c).toUpperCase()))}
            </div>
          ))}
        </Popover>
      ) : null}
    </>
  )
}

export interface ShapeTarget {
  readonly kind: ShapeSpecWire['kind']
  readonly fill: Rgb3 | null
  readonly stroke: ShapeStrokeWire | null
  readonly radius: number
  readonly sides: number
  readonly star: number
  readonly weight: number
  readonly layer: string | null
  set(patch: Partial<ShapeSpecWire>): void
}

const TOOL_KINDS: Record<string, ShapeSpecWire['kind']> = { rectangle: 'rect', roundedRect: 'rounded_rect', ellipseShape: 'ellipse', triangleShape: 'triangle', polygonShape: 'polygon', lineShape: 'line' }

export function useShapeTarget(): ShapeTarget {
  const doc = useDoc()
  const s = useApp((st) => st)
  const layer = doc?.activeLayer
  const spec = layer?.shape
  if (layer && spec) {
    return {
      kind: spec.kind,
      fill: spec.fill,
      stroke: spec.stroke ?? null,
      radius: spec.radius ?? 0,
      sides: spec.sides ?? 5,
      star: spec.star ?? 0,
      weight: spec.weight ?? 1,
      layer: layer.id,
      set: (patch) => {
        const next = { ...spec, ...patch }
        if (next.kind === 'rect' && (next.radius ?? 0) > 0) actions.updateShape(layer.id, { ...next, kind: 'rounded_rect' })
        else if (next.fill || next.stroke) actions.updateShape(layer.id, next)
      },
    }
  }
  const fg = s.fg
  return {
    kind: TOOL_KINDS[s.tool] ?? 'rect',
    fill: s.shapeFill === 'foreground' ? [fg[0], fg[1], fg[2]] : s.shapeFill,
    stroke: s.shapeStroke,
    radius: s.tool === 'triangleShape' ? s.triangleRadius : s.shapeRadius > 0 || TOOL_KINDS[s.tool] !== 'rounded_rect' ? s.shapeRadius : 10,
    sides: s.shapeSides,
    star: s.shapeStar,
    weight: s.lineWeight,
    layer: null,
    set: (patch) =>
      store.set({
        ...('fill' in patch ? { shapeFill: patch.fill ?? null } : {}),
        ...('stroke' in patch ? { shapeStroke: patch.stroke ?? null } : {}),
        ...(patch.radius !== undefined ? (s.tool === 'triangleShape' ? { triangleRadius: patch.radius } : { shapeRadius: patch.radius }) : {}),
        ...(patch.sides !== undefined ? { shapeSides: patch.sides } : {}),
        ...(patch.star !== undefined ? { shapeStar: patch.star } : {}),
        ...(patch.weight !== undefined ? { lineWeight: patch.weight } : {}),
      }),
  }
}

export function ShapeStyleControls({ target }: { target: ShapeTarget }) {
  const stroke = target.stroke
  const color = stroke?.color ?? ([0, 0, 0] as const)
  return (
    <>
      <Field label="Fill:">
        <ColorChoice value={target.fill} allowNone={!!stroke} title="Shape fill" onChange={(fill) => target.set({ fill })} />
      </Field>
      <Field label="Stroke:">
        <ColorChoice
          value={stroke ? stroke.color : null}
          allowNone={!!target.fill}
          title="Shape stroke"
          onChange={(c) => target.set({ stroke: c ? { width: stroke?.width ?? 3, color: c, align: stroke?.align ?? 'inside' } : null })}
        />
      </Field>
      {stroke ? (
        <>
          <NumberField value={stroke.width} min={0.5} max={1000} unit="px" onChange={(width) => target.set({ stroke: { ...stroke, width } })} />
          <StrokeOptions stroke={stroke} onChange={(next) => target.set({ stroke: { ...next, color } })} />
        </>
      ) : null}
      {target.kind === 'rect' || target.kind === 'rounded_rect' || target.kind === 'triangle' ? (
        <Field label="Radius:">
          <NumberField value={Math.round(target.radius)} min={0} max={10000} unit="px" onChange={(radius) => target.set({ radius })} />
        </Field>
      ) : null}
      {target.kind === 'polygon' ? (
        <>
          <Field label="Sides:">
            <NumberField value={target.sides} min={3} max={100} onChange={(sides) => target.set({ sides })} />
          </Field>
          <Field label="Indent Sides By:">
            <NumberField value={Math.round(target.star * 100)} min={0} max={99} unit="%" onChange={(v) => target.set({ star: v / 100 })} />
          </Field>
        </>
      ) : null}
      {target.kind === 'line' ? (
        <Field label="Weight:">
          <NumberField value={target.weight} min={1} max={1000} unit="px" onChange={(weight) => target.set({ weight })} />
        </Field>
      ) : null}
    </>
  )
}
