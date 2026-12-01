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
  outer_glow: { enabled: false, color: [255, 255, 190], opacity: 0.75, mode: 'screen', spread: 0, size: 5, contour: LINEAR_CONTOUR, anti_aliased: false, noise: 0 },
  inner_shadow: { enabled: false, color: [0, 0, 0], opacity: 0.75, mode: 'multiply', angle: 120, distance: 5, choke: 0, size: 5, contour: LINEAR_CONTOUR, anti_aliased: false, noise: 0 },
  inner_glow: { enabled: false, color: [255, 255, 190], opacity: 0.75, mode: 'screen', source: 'edge', choke: 0, size: 5, contour: LINEAR_CONTOUR, anti_aliased: false, noise: 0 },
  satin: { enabled: false, color: [0, 0, 0], opacity: 0.5, mode: 'multiply', angle: 19, distance: 11, size: 14, invert: true, contour: LINEAR_CONTOUR, anti_aliased: true },
  bevel_emboss: {
    enabled: false,
    style: 'inner_bevel',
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
  },
  pattern_overlay: { enabled: false, pattern_id: 'checker', w: 16, h: 16, scale: 100, opacity: 1, mode: 'normal' },
  gradient_overlay: { enabled: false, from: [0, 0, 0], to: [255, 255, 255], from_opacity: 1, to_opacity: 1, opacity: 1, mode: 'normal', style: 'linear', angle: 90, scale: 100, reverse: false },
}

export type StylePage = 'blending' | keyof LayerStyleSpec | 'bevel_contour'

export const effectOfPage = (p: StylePage): keyof LayerStyleSpec | null => (p === 'blending' ? null : p === 'bevel_contour' ? 'bevel_emboss' : p)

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
    bevel_emboss: { ...DEFAULT_STYLE.bevel_emboss, ...s.bevel_emboss },
  }
}

export const hasEffects = (s: LayerStyleSpec | undefined): boolean =>
  !!s && Object.values(s).some((e: { enabled?: boolean } | undefined) => !!e?.enabled)
