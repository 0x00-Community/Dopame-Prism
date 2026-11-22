import type { LayerNode, LayerStyleSpec } from './types.ts'

// Photoshop's defaults for each effect (protocol §5.12); a layer without a style
// starts from these with every effect off.
export const DEFAULT_STYLE: LayerStyleSpec = {
  drop_shadow: { enabled: false, color: [0, 0, 0], opacity: 0.75, mode: 'multiply', angle: 120, distance: 5, spread: 0, size: 5 },
  stroke: { enabled: false, size: 3, position: 'outside', color: [0, 0, 0], opacity: 1, mode: 'normal' },
  color_overlay: { enabled: false, color: [255, 0, 0], opacity: 1, mode: 'normal' },
  outer_glow: { enabled: false, color: [255, 255, 190], opacity: 0.75, mode: 'screen', spread: 0, size: 5 },
  inner_shadow: { enabled: false, color: [0, 0, 0], opacity: 0.75, mode: 'multiply', angle: 120, distance: 5, choke: 0, size: 5 },
  inner_glow: { enabled: false, color: [255, 255, 190], opacity: 0.75, mode: 'screen', source: 'edge', choke: 0, size: 5 },
  satin: { enabled: false, color: [0, 0, 0], opacity: 0.5, mode: 'multiply', angle: 19, distance: 11, size: 14, invert: true },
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
  },
  gradient_overlay: { enabled: false, from: [0, 0, 0], to: [255, 255, 255], opacity: 1, mode: 'normal', style: 'linear', angle: 90, scale: 100, reverse: false },
}

export type StylePage = 'blending' | 'bevel_emboss' | 'drop_shadow' | 'stroke' | 'color_overlay' | 'outer_glow' | 'inner_shadow' | 'inner_glow' | 'satin' | 'gradient_overlay'

export const STYLE_PAGES: ReadonlyArray<{ readonly id: StylePage; readonly label: string }> = [
  { id: 'blending', label: 'Blending Options' },
  { id: 'bevel_emboss', label: 'Bevel & Emboss' },
  { id: 'stroke', label: 'Stroke' },
  { id: 'inner_shadow', label: 'Inner Shadow' },
  { id: 'inner_glow', label: 'Inner Glow' },
  { id: 'satin', label: 'Satin' },
  { id: 'color_overlay', label: 'Color Overlay' },
  { id: 'gradient_overlay', label: 'Gradient Overlay' },
  { id: 'outer_glow', label: 'Outer Glow' },
  { id: 'drop_shadow', label: 'Drop Shadow' },
]

export function styleOf(node: LayerNode | undefined): LayerStyleSpec {
  const s = node?.style
  if (!s) return DEFAULT_STYLE
  return {
    drop_shadow: { ...DEFAULT_STYLE.drop_shadow, ...s.drop_shadow },
    stroke: { ...DEFAULT_STYLE.stroke, ...s.stroke },
    color_overlay: { ...DEFAULT_STYLE.color_overlay, ...s.color_overlay },
    outer_glow: { ...DEFAULT_STYLE.outer_glow, ...s.outer_glow },
    inner_shadow: { ...DEFAULT_STYLE.inner_shadow, ...s.inner_shadow },
    inner_glow: { ...DEFAULT_STYLE.inner_glow, ...s.inner_glow },
    satin: { ...DEFAULT_STYLE.satin, ...s.satin },
    gradient_overlay: { ...DEFAULT_STYLE.gradient_overlay, ...s.gradient_overlay },
    bevel_emboss: { ...DEFAULT_STYLE.bevel_emboss, ...s.bevel_emboss },
  }
}

export const hasEffects = (s: LayerStyleSpec | undefined): boolean =>
  !!s && (s.drop_shadow.enabled || s.stroke.enabled || s.color_overlay.enabled || !!s.outer_glow?.enabled || !!s.inner_shadow?.enabled || !!s.inner_glow?.enabled || !!s.gradient_overlay?.enabled || !!s.bevel_emboss?.enabled || !!s.satin?.enabled)
