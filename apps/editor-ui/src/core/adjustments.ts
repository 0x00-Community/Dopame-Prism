import type { Adjustment, AdjustKind, LayerNode } from './types.ts'

// Adjustments on the wire are flat (`{kind, ...params, lut?}`, protocol §5.7); the
// page keeps them as `{kind, params, lut}`. Destructive adjust.apply and
// adjustment layers share these conversions.

export const ADJUST_LABELS: Record<AdjustKind, string> = {
  invert: 'Invert',
  desaturate: 'Desaturate',
  threshold: 'Threshold',
  levels: 'Levels',
  hue_saturation: 'Hue/Saturation',
  curves: 'Curves',
  brightness_contrast: 'Brightness/Contrast',
  posterize: 'Posterize',
}

// Layer > New Adjustment Layer, in Photoshop's order (Desaturate is not one).
export const LAYER_ADJUSTMENTS: readonly AdjustKind[] = ['brightness_contrast', 'levels', 'curves', 'hue_saturation', 'invert', 'posterize', 'threshold']

const IDENTITY_LUT: readonly number[] = Array.from({ length: 256 }, (_, i) => i)

// What a new adjustment layer starts with: Photoshop's defaults, which leave the
// image unchanged except for the kinds that always change it.
export function defaultAdjustment(kind: AdjustKind): Adjustment {
  switch (kind) {
    case 'levels':
      return { kind, params: { in_black: 0, in_white: 255, gamma: 1, out_black: 0, out_white: 255 } }
    case 'curves':
      return { kind, params: {}, lut: IDENTITY_LUT, points: [[0, 0], [255, 255]] }
    case 'hue_saturation':
      return { kind, params: { hue: 0, saturation: 0, lightness: 0 } }
    case 'brightness_contrast':
      return { kind, params: { brightness: 0, contrast: 0 } }
    case 'posterize':
      return { kind, params: { levels: 4 } }
    case 'threshold':
      return { kind, params: { level: 128 } }
    default:
      return { kind, params: {} }
  }
}

export function adjustArgs(adj: Adjustment): { readonly kind: AdjustKind; readonly lut?: readonly number[] } & Readonly<Record<string, unknown>> {
  return { kind: adj.kind, ...adj.params, ...(adj.lut ? { lut: adj.lut } : {}), ...(adj.points ? { points: adj.points } : {}) }
}

export function adjustmentOf(node: LayerNode): Adjustment | null {
  const wire = node.adjustment
  if (!wire) return null
  const params: Record<string, number> = {}
  for (const [key, value] of Object.entries(wire)) if (typeof value === 'number') params[key] = value
  const points = Array.isArray(wire.points) ? (wire.points as Array<[number, number]>) : undefined
  return { kind: wire.kind, params, ...(wire.lut ? { lut: wire.lut } : {}), ...(points ? { points } : {}) }
}
