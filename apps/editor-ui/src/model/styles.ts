import { LINEAR_CONTOUR } from './contours.ts'
import type { LayerNode, LayerStyleSpec } from './types.ts'

export const DEFAULT_STYLE: LayerStyleSpec = {
  drop_shadow: { enabled: false, color: [0, 0, 0], opacity: 0.75, mode: 'multiply', angle: 120, distance: 5, spread: 0, size: 5, contour: LINEAR_CONTOUR, anti_aliased: false, noise: 0 },
  stroke: {
    enabled: false,
    size: 3,
    position: 'outside',
    color: [0, 0, 0],
    opacity: 1,
    mode: 'normal',
    fill_type: 'color',
    gradient: { from: [0, 0, 0], to: [255, 255, 255], style: 'linear', angle: 90, scale: 100, reverse: false },
    pattern: { pattern_id: 'checker', w: 16, h: 16, scale: 100 },
  },
  color_overlay: { enabled: false, color: [255, 0, 0], opacity: 1, mode: 'normal' },
  outer_glow: {
    enabled: false,
    color: [255, 255, 190],
    opacity: 0.75,
    mode: 'screen',
    spread: 0,
    size: 5,
    contour: LINEAR_CONTOUR,
    anti_aliased: false,
    noise: 0,
    range: 50,
    jitter: 0,
    fill_type: 'color',
  },
  inner_shadow: { enabled: false, color: [0, 0, 0], opacity: 0.75, mode: 'multiply', angle: 120, distance: 5, choke: 0, size: 5, contour: LINEAR_CONTOUR, anti_aliased: false, noise: 0 },
  inner_glow: {
    enabled: false,
    color: [255, 255, 190],
    opacity: 0.75,
    mode: 'screen',
    source: 'edge',
    choke: 0,
    size: 5,
    contour: LINEAR_CONTOUR,
    anti_aliased: false,
    noise: 0,
    range: 50,
    jitter: 0,
    fill_type: 'color',
  },
  satin: { enabled: false, color: [0, 0, 0], opacity: 0.5, mode: 'multiply', angle: 19, distance: 11, size: 14, invert: true, contour: LINEAR_CONTOUR, anti_aliased: true },
  bevel_emboss: {
    enabled: false,
    style: 'inner_bevel',
    technique: 'smooth',
    depth: 100,
    direction: 'up',
    size: 5,
    soften: 0,
    angle: 120,
    altitude: 30,
    highlight_color: [255, 255, 255],
    highlight_mode: 'screen',
    highlight_opacity: 0.75,
    shadow_color: [0, 0, 0],
    shadow_mode: 'multiply',
    shadow_opacity: 0.75,
    gloss_contour: LINEAR_CONTOUR,
    gloss_anti_aliased: false,
    contour_enabled: false,
    contour: LINEAR_CONTOUR,
    contour_anti_aliased: false,
    texture: { enabled: false, pattern_id: 'checker', w: 16, h: 16, scale: 100, depth: 100, invert: false, link: true },
  },
  pattern_overlay: { enabled: false, pattern_id: 'checker', w: 16, h: 16, scale: 100, opacity: 1, mode: 'normal' },
  gradient_overlay: { enabled: false, from: [0, 0, 0], to: [255, 255, 255], from_opacity: 1, to_opacity: 1, opacity: 1, mode: 'normal', style: 'linear', angle: 90, scale: 100, reverse: false },
}

export type MultiKind = 'drop_shadow' | 'inner_shadow' | 'stroke' | 'color_overlay' | 'gradient_overlay'
export const MULTI_KINDS: readonly MultiKind[] = ['drop_shadow', 'inner_shadow', 'stroke', 'color_overlay', 'gradient_overlay']
export const MAX_INSTANCES = 10
export type EffectKey = Exclude<keyof LayerStyleSpec, `${MultiKind}_more`>
export type StylePage = 'blending' | EffectKey | 'bevel_contour' | 'bevel_texture' | `${MultiKind}~${number}`

export const moreKey = <K extends MultiKind>(k: K): `${K}_more` => `${k}_more`
export const isMultiKind = (k: string): k is MultiKind => (MULTI_KINDS as readonly string[]).includes(k)

export function instancePage(p: StylePage): { readonly kind: MultiKind; readonly index: number } | null {
  const at = p.indexOf('~')
  if (at < 0) return null
  const kind = p.slice(0, at)
  return isMultiKind(kind) ? { kind, index: Number(p.slice(at + 1)) } : null
}

export const effectOfPage = (p: StylePage): EffectKey | null => {
  if (p === 'blending') return null
  if (p === 'bevel_contour' || p === 'bevel_texture') return 'bevel_emboss'
  return instancePage(p)?.kind ?? (p as EffectKey)
}

export interface StyleInstance {
  readonly kind: MultiKind
  readonly index: number
  readonly channel: number
  readonly effect: { readonly enabled: boolean; readonly opacity: number; readonly mode: string }
}

export function styleInstances(s: LayerStyleSpec): StyleInstance[] {
  const out: StyleInstance[] = []
  for (const kind of MULTI_KINDS) {
    const list = (s[moreKey(kind)] ?? []) as readonly StyleInstance['effect'][]
    list.forEach((effect, index) => out.push({ kind, index, channel: out.length + 1, effect }))
  }
  return out
}

export const STYLE_PAGES: ReadonlyArray<{ readonly id: StylePage; readonly label: string }> = [
  { id: 'blending', label: 'Blending Options' },
  { id: 'bevel_emboss', label: 'Bevel & Emboss' },
  { id: 'stroke', label: 'Stroke' },
  { id: 'inner_shadow', label: 'Inner Shadow' },
  { id: 'inner_glow', label: 'Inner Glow' },
  { id: 'satin', label: 'Satin' },
  { id: 'color_overlay', label: 'Color Overlay' },
  { id: 'gradient_overlay', label: 'Gradient Overlay' },
  { id: 'pattern_overlay', label: 'Pattern Overlay' },
  { id: 'outer_glow', label: 'Outer Glow' },
  { id: 'drop_shadow', label: 'Drop Shadow' },
]

export function styleOf(node: LayerNode | undefined): LayerStyleSpec {
  const s = node?.style
  if (!s) return DEFAULT_STYLE
  return {
    ...(s.drop_shadow_more?.length ? { drop_shadow_more: s.drop_shadow_more.map((e) => ({ ...DEFAULT_STYLE.drop_shadow, ...e })) } : {}),
    ...(s.inner_shadow_more?.length ? { inner_shadow_more: s.inner_shadow_more.map((e) => ({ ...DEFAULT_STYLE.inner_shadow, ...e })) } : {}),
    ...(s.stroke_more?.length ? { stroke_more: s.stroke_more.map((e) => ({ ...DEFAULT_STYLE.stroke, ...e })) } : {}),
    ...(s.color_overlay_more?.length ? { color_overlay_more: s.color_overlay_more.map((e) => ({ ...DEFAULT_STYLE.color_overlay, ...e })) } : {}),
    ...(s.gradient_overlay_more?.length ? { gradient_overlay_more: s.gradient_overlay_more.map((e) => ({ ...DEFAULT_STYLE.gradient_overlay, ...e })) } : {}),
    drop_shadow: { ...DEFAULT_STYLE.drop_shadow, ...s.drop_shadow },
    stroke: { ...DEFAULT_STYLE.stroke, ...s.stroke, pattern: s.stroke?.pattern?.w ? s.stroke.pattern : DEFAULT_STYLE.stroke.pattern },
    color_overlay: { ...DEFAULT_STYLE.color_overlay, ...s.color_overlay },
    outer_glow: { ...DEFAULT_STYLE.outer_glow, ...s.outer_glow },
    inner_shadow: { ...DEFAULT_STYLE.inner_shadow, ...s.inner_shadow },
    inner_glow: { ...DEFAULT_STYLE.inner_glow, ...s.inner_glow },
    satin: { ...DEFAULT_STYLE.satin, ...s.satin },
    gradient_overlay: { ...DEFAULT_STYLE.gradient_overlay, ...s.gradient_overlay },
    pattern_overlay: {
      ...DEFAULT_STYLE.pattern_overlay,
      ...s.pattern_overlay,
      ...(s.pattern_overlay?.w ? {} : { pattern_id: DEFAULT_STYLE.pattern_overlay.pattern_id, w: DEFAULT_STYLE.pattern_overlay.w, h: DEFAULT_STYLE.pattern_overlay.h }),
    },
    bevel_emboss: {
      ...DEFAULT_STYLE.bevel_emboss,
      ...s.bevel_emboss,
      texture: s.bevel_emboss?.texture?.w ? s.bevel_emboss.texture : DEFAULT_STYLE.bevel_emboss.texture,
    },
  }
}

export const hasEffects = (s: LayerStyleSpec | undefined): boolean =>
  !!s &&
  Object.values(s).some((e: { enabled?: boolean } | readonly { enabled?: boolean }[] | undefined) => (Array.isArray(e) ? e.some((x) => !!x.enabled) : !!(e as { enabled?: boolean } | undefined)?.enabled))
