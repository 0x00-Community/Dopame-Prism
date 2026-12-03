import type { TextRun, TextSpec } from './types.ts'

export type RunStyle = Omit<TextRun, 'length'>

export const RUN_KEYS = [
  'font',
  'size',
  'color',
  'tracking',
  'baseline_shift',
  'faux_bold',
  'faux_italic',
  'underline',
  'strike',
  'upright_roman',
  'tcy',
  'kerning',
  'h_scale',
  'v_scale',
  'caps',
  'position',
  'ligatures',
  'dligatures',
  'contextual',
  'swash',
  'stylistic',
  'titling',
  'ordinals',
  'fractions',
  'oldstyle',
] as const

export const PARAGRAPH_KEYS = ['indent_left', 'indent_right', 'indent_first', 'space_before', 'space_after'] as const

type RunKey = (typeof RUN_KEYS)[number]

const BASE_KEYS: ReadonlySet<RunKey> = new Set(['font', 'size', 'color', 'tracking'])

const RUN_DEFAULTS: Readonly<Partial<Record<RunKey, unknown>>> = {
  baseline_shift: 0,
  faux_bold: false,
  faux_italic: false,
  underline: false,
  strike: false,
  upright_roman: false,
  tcy: false,
  kerning: 'metrics',
  h_scale: 100,
  v_scale: 100,
  caps: 'normal',
  position: 'normal',
  dligatures: false,
  contextual: true,
  swash: false,
  stylistic: false,
  titling: false,
  ordinals: false,
  fractions: false,
  oldstyle: false,
}

function same(a: unknown, b: unknown): boolean {
  return JSON.stringify(a) === JSON.stringify(b)
}

function pick(style: RunStyle): RunStyle {
  const out: Record<string, unknown> = {}
  for (const k of RUN_KEYS) if (style[k] !== undefined) out[k] = style[k]
  return out as RunStyle
}

function baseStyle(spec: TextSpec): RunStyle {
  return { ...pick(spec), font: spec.font, size: spec.size, color: spec.color, tracking: spec.tracking ?? 0 }
}

function effective(spec: TextSpec, run: RunStyle): Required<Pick<RunStyle, 'font' | 'size' | 'color' | 'tracking'>> & RunStyle {
  return { ...baseStyle(spec), ...pick(run) } as Required<Pick<RunStyle, 'font' | 'size' | 'color' | 'tracking'>> & RunStyle
}

export function runsOf(spec: TextSpec): TextRun[] {
  if (spec.runs && spec.runs.length > 0) return spec.runs.map((r) => ({ ...r }))
  return [{ length: spec.content.length }]
}

export function styleAt(spec: TextSpec, index: number): ReturnType<typeof effective> {
  const runs = runsOf(spec)
  const at = Math.max(0, Math.min(index, spec.content.length - 1))
  let pos = 0
  for (const r of runs) {
    if (at < pos + r.length) return effective(spec, r)
    pos += r.length
  }
  return effective(spec, runs[runs.length - 1] ?? { length: 0 })
}

function strip(spec: TextSpec, style: RunStyle): RunStyle {
  const base = baseStyle(spec)
  const out: Record<string, unknown> = {}
  for (const k of RUN_KEYS) {
    const v = style[k]
    if (v === undefined) continue
    const layer = base[k as keyof RunStyle]
    if (layer !== undefined ? same(v, layer) : same(v, RUN_DEFAULTS[k])) continue
    out[k] = v
  }
  return out as RunStyle
}

export function normalize(spec: TextSpec, runs: readonly TextRun[]): TextSpec {
  const merged: TextRun[] = []
  for (const r of runs) {
    if (r.length <= 0) continue
    const style = strip(spec, r)
    const prev = merged[merged.length - 1]
    if (prev && same(strip(spec, prev), style)) merged[merged.length - 1] = { ...prev, length: prev.length + r.length }
    else merged.push({ ...style, length: r.length })
  }
  const { runs: _old, ...rest } = spec
  if (merged.length === 0) return rest
  if (merged.length === 1) {
    const only = merged[0]!
    const { length: _l, ...style } = only
    const lifted: Record<string, unknown> = {}
    const left: Record<string, unknown> = {}
    for (const [k, v] of Object.entries(style)) (BASE_KEYS.has(k as RunKey) ? lifted : left)[k] = v
    const next = { ...rest, ...lifted } as TextSpec
    return Object.keys(left).length === 0 ? next : { ...next, runs: [{ ...(left as RunStyle), length: only.length }] }
  }
  return { ...rest, runs: merged }
}

export function applyToRange(spec: TextSpec, start: number, end: number, patch: RunStyle): TextSpec {
  const a = Math.max(0, Math.min(start, end))
  const b = Math.min(spec.content.length, Math.max(start, end))
  if (b <= a) return spec
  const out: TextRun[] = []
  let pos = 0
  for (const r of runsOf(spec)) {
    const r0 = pos
    const r1 = pos + r.length
    pos = r1
    const style = effective(spec, r)
    const pieces: Array<[number, number, boolean]> = [
      [r0, Math.min(r1, a), false],
      [Math.max(r0, a), Math.min(r1, b), true],
      [Math.max(r0, b), r1, false],
    ]
    for (const [p0, p1, inside] of pieces) if (p1 > p0) out.push({ ...(inside ? { ...style, ...patch } : style), length: p1 - p0 })
  }
  return normalize(spec, out)
}

export function applyToAll(spec: TextSpec, patch: RunStyle): TextSpec {
  if (!spec.runs && Object.keys(patch).every((k) => BASE_KEYS.has(k as RunKey))) return { ...spec, ...patch } as TextSpec
  const runs = runsOf(spec).map((r) => ({ ...effective(spec, r), ...patch, length: r.length }))
  const base: Record<string, unknown> = {}
  for (const [k, v] of Object.entries(patch)) if (BASE_KEYS.has(k as RunKey)) base[k] = v
  return normalize({ ...spec, ...base }, runs)
}

export function editContent(spec: TextSpec, content: string): TextSpec {
  if (!spec.runs) return { ...spec, content }
  const old = spec.content
  let p = 0
  while (p < old.length && p < content.length && old[p] === content[p]) p++
  let s = 0
  while (s < old.length - p && s < content.length - p && old[old.length - 1 - s] === content[content.length - 1 - s]) s++
  const removedEnd = old.length - s
  const inserted = content.length - p - s
  const runs = runsOf(spec)
  const out: TextRun[] = []
  let pos = 0
  let host = -1
  for (let i = 0; i < runs.length; i++) {
    const r = runs[i]!
    const r0 = pos
    const r1 = pos + r.length
    pos = r1
    const keep = Math.max(0, Math.min(r1, p) - r0) + Math.max(0, r1 - Math.max(r0, removedEnd))
    out.push({ ...r, length: keep })
    if (host < 0 && ((p > r0 && p <= r1) || (p === 0 && i === 0))) host = i
  }
  if (host < 0) host = out.length - 1
  if (inserted > 0 && out[host]) out[host] = { ...out[host]!, length: out[host]!.length + inserted }
  return normalize({ ...spec, content }, out)
}

export function scaleText(spec: TextSpec, m: readonly number[]): TextSpec | null {
  if (m.length !== 6) return null
  const [a, b, c, d, e, f] = m as [number, number, number, number, number, number]
  if (Math.abs(b) > 1e-9 || Math.abs(c) > 1e-9 || a <= 0 || Math.abs(a - d) > 1e-6 * Math.max(1, Math.abs(a))) return null
  const s = a
  const r2 = (v: number) => Math.round(v * 100) / 100
  const scaled = (v: number | undefined) => (v === undefined ? undefined : r2(v * s))
  return {
    ...spec,
    x: r2(a * spec.x + e),
    y: r2(d * spec.y + f),
    size: r2(spec.size * s),
    leading: r2(spec.leading * s),
    ...(spec.box ? { box: { w: Math.max(1, Math.round(spec.box.w * s)), h: Math.max(1, Math.round(spec.box.h * s)) } } : {}),
    ...Object.fromEntries(PARAGRAPH_KEYS.filter((k) => spec[k] !== undefined).map((k) => [k, r2(spec[k]! * s)])),
    ...(spec.runs
      ? {
          runs: spec.runs.map((run) => ({
            ...run,
            ...(run.size !== undefined ? { size: scaled(run.size) } : {}),
            ...(run.baseline_shift !== undefined ? { baseline_shift: scaled(run.baseline_shift) } : {}),
          })),
        }
      : {}),
  }
}
