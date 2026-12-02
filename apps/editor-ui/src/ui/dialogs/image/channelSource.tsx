import type { CalcBlend, ChannelSourceWire } from '../../../model/ops.ts'
import type { DocumentSession as Session } from '../../../session/session.ts'
import { BLEND_MODES } from '../../../model/types.ts'
import { Check, Dropdown, Field, NumberField, Slider } from '../../widgets/widgets.tsx'

const CALC_EXCLUDED: ReadonlySet<string> = new Set(['dissolve', 'subtract', 'hue', 'saturation', 'color', 'luminosity'])

export const CALC_BLENDS: readonly { id: CalcBlend; label: string; group: number }[] = [
  ...BLEND_MODES.filter((m) => !CALC_EXCLUDED.has(m.id)),
  { id: 'add', label: 'Add', group: 6 },
  { id: 'subtract', label: 'Subtract', group: 6 },
]

export type FirstChannel = 'rgb' | 'gray'

function sourceLayers(doc: Session | null) {
  return (doc?.layers ?? []).filter((n) => n.kind !== 'group' && n.kind !== 'adjustment')
}

export function channelOptions(doc: Session | null, sourceId: string, first: FirstChannel): { id: string; label: string; group: number }[] {
  const gray = doc?.snapshot.color_mode === 'gray' || doc?.snapshot.color_mode === 'duotone'
  const layer = sourceId === 'merged' ? null : sourceLayers(doc).find((n) => n.id === sourceId)
  const out: { id: string; label: string; group: number }[] = [{ id: first, label: first === 'rgb' && !gray ? 'RGB' : 'Gray', group: 0 }]
  if (!gray) out.push({ id: 'red', label: 'Red', group: 0 }, { id: 'green', label: 'Green', group: 0 }, { id: 'blue', label: 'Blue', group: 0 })
  if (layer) out.push({ id: 'transparency', label: 'Transparency', group: 1 })
  if (layer && (layer.mask || layer.vector_mask)) out.push({ id: 'mask', label: 'Layer Mask', group: 1 })
  if (doc?.selection) out.push({ id: 'selection', label: 'Selection', group: 2 })
  for (const ch of doc?.channels ?? []) if (!ch.quick_mask) out.push({ id: `#${ch.id}`, label: ch.name, group: 2 })
  return out
}

export function normalizeSource(doc: Session | null, s: ChannelSourceWire, first: FirstChannel): ChannelSourceWire {
  const source_id = s.source_id === 'merged' || sourceLayers(doc).some((n) => n.id === s.source_id) ? s.source_id : 'merged'
  const channel = channelOptions(doc, source_id, first).some((o) => o.id === s.channel) ? s.channel : first
  return { source_id, channel, invert: s.invert }
}

export function ChannelSourceFields({
  doc,
  value,
  first,
  onChange,
}: {
  doc: Session | null
  value: ChannelSourceWire
  first: FirstChannel
  onChange: (v: ChannelSourceWire) => void
}) {
  return (
    <>
      <Field label="Layer:">
        <Dropdown<string>
          value={value.source_id}
          options={[{ id: 'merged', label: 'Merged' }, ...sourceLayers(doc).map((n) => ({ id: n.id, label: n.name }))]}
          width={200}
          onChange={(source_id) => onChange(normalizeSource(doc, { ...value, source_id }, first))}
        />
      </Field>
      <Field label="Channel:">
        <span className="calc-channel">
          <Dropdown<string> value={value.channel} options={channelOptions(doc, value.source_id, first)} width={140} onChange={(channel) => onChange({ ...value, channel })} />
          <Check label="Invert" checked={value.invert} onChange={(invert) => onChange({ ...value, invert })} />
        </span>
      </Field>
    </>
  )
}

export interface BlendState {
  readonly mode: CalcBlend
  readonly opacity: number
  readonly scale: number
  readonly offset: number
  readonly masked: boolean
  readonly mask: ChannelSourceWire
}

export function blendArgs(doc: Session | null, b: BlendState) {
  return {
    mode: b.mode,
    opacity: b.opacity / 100,
    ...(b.mode === 'add' || b.mode === 'subtract' ? { scale: b.scale, offset: b.offset } : {}),
    ...(b.masked ? { mask: normalizeSource(doc, b.mask, 'gray') } : {}),
  }
}

export function BlendFields({ doc, value, onChange }: { doc: Session | null; value: BlendState; onChange: (v: BlendState) => void }) {
  const arithmetic = value.mode === 'add' || value.mode === 'subtract'
  return (
    <>
      <Field label="Blending:">
        <Dropdown<CalcBlend> value={value.mode} options={CALC_BLENDS} width={170} onChange={(mode) => onChange({ ...value, mode })} />
      </Field>
      <Field label="Opacity:">
        <Slider value={value.opacity} min={0} max={100} format={(v) => `${v}%`} onChange={(opacity) => onChange({ ...value, opacity })} width={200} />
      </Field>
      {arithmetic ? (
        <Field label="Scale:">
          <span className="calc-channel">
            <NumberField value={value.scale} min={1} max={2} step={0.001} width={64} onChange={(scale) => onChange({ ...value, scale })} />
            <span className="muted">Offset:</span>
            <NumberField value={value.offset} min={-255} max={255} width={56} onChange={(offset) => onChange({ ...value, offset })} />
          </span>
        </Field>
      ) : null}
      <Check label="Mask…" checked={value.masked} onChange={(masked) => onChange({ ...value, masked })} />
      {value.masked ? (
        <ChannelSourceFields doc={doc} value={normalizeSource(doc, value.mask, 'gray')} first="gray" onChange={(mask) => onChange({ ...value, mask })} />
      ) : null}
    </>
  )
}

export const DEFAULT_BLEND: BlendState = {
  mode: 'multiply',
  opacity: 100,
  scale: 1,
  offset: 0,
  masked: false,
  mask: { source_id: 'merged', channel: 'gray', invert: false },
}
