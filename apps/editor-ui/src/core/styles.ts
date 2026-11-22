import type { LayerNode, LayerStyleSpec } from './types.ts'

// Photoshop's defaults for each effect (protocol §5.12); a layer without a style
// starts from these with every effect off.
export const DEFAULT_STYLE: LayerStyleSpec = {
  drop_shadow: { enabled: false, color: [0, 0, 0], opacity: 0.75, mode: 'multiply', angle: 120, distance: 5, spread: 0, size: 5 },
  stroke: { enabled: false, size: 3, position: 'outside', color: [0, 0, 0], opacity: 1, mode: 'normal' },
  color_overlay: { enabled: false, color: [255, 0, 0], opacity: 1, mode: 'normal' },
}

export type StylePage = 'blending' | 'drop_shadow' | 'stroke' | 'color_overlay'

export const STYLE_PAGES: ReadonlyArray<{ readonly id: StylePage; readonly label: string }> = [
  { id: 'blending', label: 'Blending Options' },
  { id: 'drop_shadow', label: 'Drop Shadow' },
  { id: 'stroke', label: 'Stroke' },
  { id: 'color_overlay', label: 'Color Overlay' },
]

export function styleOf(node: LayerNode | undefined): LayerStyleSpec {
  const s = node?.style
  if (!s) return DEFAULT_STYLE
  return {
    drop_shadow: { ...DEFAULT_STYLE.drop_shadow, ...s.drop_shadow },
    stroke: { ...DEFAULT_STYLE.stroke, ...s.stroke },
    color_overlay: { ...DEFAULT_STYLE.color_overlay, ...s.color_overlay },
  }
}

export const hasEffects = (s: LayerStyleSpec | undefined): boolean => !!s && (s.drop_shadow.enabled || s.stroke.enabled || s.color_overlay.enabled)
