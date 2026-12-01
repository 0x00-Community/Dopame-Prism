export type ViaCopyPlan =
  | { readonly kind: 'pixels' }
  | { readonly kind: 'duplicate' }
  | { readonly kind: 'none' }
  | { readonly kind: 'refuse'; readonly message: string }

const RASTERIZE: Readonly<Record<string, string>> = {
  text: 'the type layer must be rasterized first (Layer > Rasterize Type)',
  shape: 'the shape layer must be rasterized first (Layer > Rasterize Shape)',
  smart: 'the smart object must be rasterized first (Layer > Rasterize Smart Object)',
  fill: 'the fill layer must be rasterized first (Layer > Rasterize Fill Content)',
}

export function viaCopyPlan(layerKind: string, cut: boolean, hasSelection: boolean): ViaCopyPlan {
  if (!hasSelection) return cut ? { kind: 'none' } : { kind: 'duplicate' }
  if (layerKind === 'raster') return { kind: 'pixels' }
  if (!cut) return { kind: 'duplicate' }
  return { kind: 'refuse', message: `Could not complete the Layer via Cut command because ${RASTERIZE[layerKind] ?? 'the target layer has no pixels'}.` }
}
