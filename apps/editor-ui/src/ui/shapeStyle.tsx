import { useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { rgbToHex } from '../core/color.ts'
import { store, useApp, useDoc } from '../core/store.ts'
import type { Rgb3, ShapeSpecWire, ShapeStrokeWire } from '../core/types.ts'
import { SWATCH_GROUPS } from './panels/color.tsx'
import { Popover } from './popover.tsx'
import { Dropdown, Field, NumberInput } from './widgets.tsx'

const ALIGNS = [
  { id: 'inside', label: 'Inside' },
  { id: 'center', label: 'Center' },
  { id: 'outside', label: 'Outside' },
] as const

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

const TOOL_KINDS: Record<string, ShapeSpecWire['kind']> = { rectangle: 'rect', roundedRect: 'rounded_rect', ellipseShape: 'ellipse', polygonShape: 'polygon', lineShape: 'line' }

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
    radius: s.shapeRadius > 0 || TOOL_KINDS[s.tool] !== 'rounded_rect' ? s.shapeRadius : 10,
    sides: s.shapeSides,
    star: s.shapeStar,
    weight: s.lineWeight,
    layer: null,
    set: (patch) =>
      store.set({
        ...('fill' in patch ? { shapeFill: patch.fill ?? null } : {}),
        ...('stroke' in patch ? { shapeStroke: patch.stroke ?? null } : {}),
        ...(patch.radius !== undefined ? { shapeRadius: patch.radius } : {}),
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
          <NumberInput value={stroke.width} min={0.5} max={1000} unit="px" onChange={(width) => target.set({ stroke: { ...stroke, width } })} />
          <Dropdown<ShapeStrokeWire['align']> value={stroke.align} options={ALIGNS} width={84} onChange={(align) => target.set({ stroke: { ...stroke, width: stroke.width, color, align } })} />
        </>
      ) : null}
      {target.kind === 'rect' || target.kind === 'rounded_rect' ? (
        <Field label="Radius:">
          <NumberInput value={Math.round(target.radius)} min={0} max={10000} unit="px" onChange={(radius) => target.set({ radius })} />
        </Field>
      ) : null}
      {target.kind === 'polygon' ? (
        <>
          <Field label="Sides:">
            <NumberInput value={target.sides} min={3} max={100} onChange={(sides) => target.set({ sides })} />
          </Field>
          <Field label="Indent Sides By:">
            <NumberInput value={Math.round(target.star * 100)} min={0} max={99} unit="%" onChange={(v) => target.set({ star: v / 100 })} />
          </Field>
        </>
      ) : null}
      {target.kind === 'line' ? (
        <Field label="Weight:">
          <NumberInput value={target.weight} min={1} max={1000} unit="px" onChange={(weight) => target.set({ weight })} />
        </Field>
      ) : null}
    </>
  )
}
