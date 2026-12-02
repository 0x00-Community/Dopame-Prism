import { store, type AppState } from '../../state/store.ts'
import { guardLayer } from './guard.ts'

const LAYER_COMMANDS = {
  matchColor: 'Match Color',
  applyImage: 'Apply Image',
} as const satisfies Partial<Record<NonNullable<AppState['dialog']>, string>>

const FILTERS = {
  filterGallery: 'Filter Gallery',
  cameraRaw: 'Camera Raw Filter',
  lensCorrection: 'Lens Correction',
  colorLookup: 'Color Lookup',
  shadowsHighlights: 'Shadows/Highlights',
  hdrToning: 'HDR Toning',
  lensBlur: 'Lens Blur',
  radialBlur: 'Radial Blur',
  shapeBlur: 'Shape Blur',
  smartBlur: 'Smart Blur',
  displace: 'Displace',
  shear: 'Shear',
  reduceNoise: 'Reduce Noise',
  colorHalftone: 'Color Halftone',
  mezzotint: 'Mezzotint',
  lightingEffects: 'Lighting Effects',
  flame: 'Flame',
  pictureFrame: 'Picture Frame',
  tree: 'Tree',
  smartSharpen: 'Smart Sharpen',
  extrude: 'Extrude',
  oilPaint: 'Oil Paint',
  deInterlace: 'De-Interlace',
} as const satisfies Partial<Record<NonNullable<AppState['dialog']>, string>>

type PixelDialog = keyof typeof LAYER_COMMANDS | keyof typeof FILTERS

export function openPixelDialog(dialog: PixelDialog): void {
  const doc = store.doc
  if (doc?.activeLayer) {
    const filter = dialog in FILTERS
    const name = filter ? FILTERS[dialog as keyof typeof FILTERS] : LAYER_COMMANDS[dialog as keyof typeof LAYER_COMMANDS]
    if (!guardLayer(doc, { text: `using ${name}`, smartFilters: filter })) return
  }
  store.set({ dialog })
}
