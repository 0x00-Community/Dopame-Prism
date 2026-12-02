import * as actions from '../../../actions/index.ts'
import { CONVERTIBLE } from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function filterMenu({ hasDoc }: MenuContext): MenuEntry[] {
  return [
    { label: store.state.lastFilter ? actions.filterLabel(store.state.lastFilter.filter.kind) : 'Last Filter', keys: '⌃⌘F', run: actions.applyLastFilter, disabled: !hasDoc || !store.state.lastFilter },
    'separator',
    { label: 'Filter Gallery…', run: () => actions.openPixelDialog('filterGallery'), disabled: !hasDoc },
    { label: 'Camera Raw Filter…', keys: '⇧⌘A', run: () => actions.openPixelDialog('cameraRaw'), disabled: !hasDoc },
    { label: 'Lens Correction…', keys: '⇧⌘R', run: () => actions.openPixelDialog('lensCorrection'), disabled: !hasDoc },
    { label: 'Convert for Smart Filters', run: () => actions.convertToSmartObject(), disabled: !CONVERTIBLE.has(store.doc?.activeLayer?.kind ?? '') },
    'separator',
    { label: 'Liquify…', keys: '⇧⌘X', run: actions.openLiquify, disabled: !hasDoc },
    'separator',
    {
      label: 'Blur Gallery',
      disabled: !hasDoc,
      items: [
        { label: 'Field Blur…', run: actions.beginFieldBlur, disabled: !hasDoc },
        { label: 'Iris Blur…', run: actions.beginIrisBlur, disabled: !hasDoc },
        { label: 'Tilt-Shift…', run: actions.beginTiltShift, disabled: !hasDoc },
      ],
    },
    {
      label: 'Blur',
      disabled: !hasDoc,
      items: [
        { label: 'Average', run: () => actions.applyFilter({ kind: 'average', radius: 1 }), disabled: !hasDoc },
        { label: 'Blur', run: () => actions.applyFilterNow({ kind: 'blur', radius: 1 }), disabled: !hasDoc },
        { label: 'Blur More', run: () => actions.applyFilterNow({ kind: 'blur_more', radius: 1 }), disabled: !hasDoc },
        'separator',
        { label: 'Box Blur…', run: () => store.set({ dialog: 'boxBlur' }), disabled: !hasDoc },
        { label: 'Gaussian Blur…', run: () => store.set({ dialog: 'gaussianBlur' }), disabled: !hasDoc },
        { label: 'Lens Blur…', run: () => actions.openPixelDialog('lensBlur'), disabled: !hasDoc },
        { label: 'Motion Blur…', run: () => store.set({ dialog: 'motionBlur' }), disabled: !hasDoc },
        { label: 'Radial Blur…', run: () => actions.openPixelDialog('radialBlur'), disabled: !hasDoc },
        { label: 'Shape Blur…', run: () => actions.openPixelDialog('shapeBlur'), disabled: !hasDoc },
        { label: 'Smart Blur…', run: () => actions.openPixelDialog('smartBlur'), disabled: !hasDoc },
        { label: 'Surface Blur…', run: () => store.set({ dialog: 'surfaceBlur' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Distort',
      disabled: !hasDoc,
      items: [
        { label: 'Displace…', run: () => actions.openPixelDialog('displace'), disabled: !hasDoc },
        { label: 'Pinch…', run: () => store.set({ dialog: 'pinch' }), disabled: !hasDoc },
        { label: 'Polar Coordinates…', run: () => store.set({ dialog: 'polar' }), disabled: !hasDoc },
        { label: 'Ripple…', run: () => store.set({ dialog: 'ripple' }), disabled: !hasDoc },
        { label: 'Shear…', run: () => actions.openPixelDialog('shear'), disabled: !hasDoc },
        { label: 'Spherize…', run: () => store.set({ dialog: 'spherize' }), disabled: !hasDoc },
        { label: 'Twirl…', run: () => store.set({ dialog: 'twirl' }), disabled: !hasDoc },
        { label: 'Wave…', run: () => store.set({ dialog: 'wave' }), disabled: !hasDoc },
        { label: 'ZigZag…', run: () => store.set({ dialog: 'zigzag' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Noise',
      disabled: !hasDoc,
      items: [
        { label: 'Add Noise…', run: () => store.set({ dialog: 'addNoise' }), disabled: !hasDoc },
        { label: 'Despeckle', run: () => actions.applyFilterNow({ kind: 'despeckle', radius: 1 }), disabled: !hasDoc },
        { label: 'Dust & Scratches…', run: () => store.set({ dialog: 'dustScratches' }), disabled: !hasDoc },
        { label: 'Median…', run: () => store.set({ dialog: 'median' }), disabled: !hasDoc },
        { label: 'Reduce Noise…', run: () => actions.openPixelDialog('reduceNoise'), disabled: !hasDoc },
      ],
    },
    {
      label: 'Pixelate',
      disabled: !hasDoc,
      items: [
        { label: 'Color Halftone…', run: () => actions.openPixelDialog('colorHalftone'), disabled: !hasDoc },
        { label: 'Crystallize…', run: () => store.set({ dialog: 'crystallize' }), disabled: !hasDoc },
        { label: 'Facet', run: () => actions.applyFilterNow({ kind: 'facet', radius: 1 }), disabled: !hasDoc },
        { label: 'Fragment', run: () => actions.applyFilterNow({ kind: 'fragment', radius: 1 }), disabled: !hasDoc },
        { label: 'Mezzotint…', run: () => actions.openPixelDialog('mezzotint'), disabled: !hasDoc },
        { label: 'Mosaic…', run: () => store.set({ dialog: 'mosaic' }), disabled: !hasDoc },
        { label: 'Pointillize…', run: () => store.set({ dialog: 'pointillize' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Render',
      disabled: !hasDoc,
      items: [
        { label: 'Clouds', run: () => actions.renderClouds(false), disabled: !hasDoc },
        { label: 'Difference Clouds', run: () => actions.renderClouds(true), disabled: !hasDoc },
        { label: 'Lens Flare…', run: () => store.set({ dialog: 'lensFlare' }), disabled: !hasDoc },
        { label: 'Lighting Effects…', run: () => actions.openPixelDialog('lightingEffects'), disabled: !hasDoc },
        { label: 'Fibers…', run: () => store.set({ dialog: 'fibers' }), disabled: !hasDoc },
        { label: 'Flame…', run: () => actions.openPixelDialog('flame'), disabled: !hasDoc },
        { label: 'Picture Frame…', run: () => actions.openPixelDialog('pictureFrame'), disabled: !hasDoc },
        { label: 'Tree…', run: () => actions.openPixelDialog('tree'), disabled: !hasDoc },
      ],
    },
    {
      label: 'Sharpen',
      disabled: !hasDoc,
      items: [
        { label: 'Sharpen', run: () => actions.applyFilterNow({ kind: 'sharpen', radius: 1 }), disabled: !hasDoc },
        { label: 'Sharpen Edges', run: () => actions.applyFilter({ kind: 'sharpen_edges', radius: 1 }), disabled: !hasDoc },
        { label: 'Sharpen More', run: () => actions.applyFilterNow({ kind: 'sharpen_more', radius: 1 }), disabled: !hasDoc },
        'separator',
        { label: 'Smart Sharpen…', run: () => actions.openPixelDialog('smartSharpen'), disabled: !hasDoc },
        { label: 'Unsharp Mask…', run: () => store.set({ dialog: 'unsharpMask' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Stylize',
      disabled: !hasDoc,
      items: [
        { label: 'Diffuse', run: () => actions.applyFilterNow({ kind: 'diffuse', radius: 1 }), disabled: !hasDoc },
        { label: 'Emboss…', run: () => store.set({ dialog: 'emboss' }), disabled: !hasDoc },
        { label: 'Extrude…', run: () => actions.openPixelDialog('extrude'), disabled: !hasDoc },
        { label: 'Find Edges', run: () => actions.applyFilter({ kind: 'find_edges', radius: 1 }), disabled: !hasDoc },
        { label: 'Oil Paint…', run: () => actions.openPixelDialog('oilPaint'), disabled: !hasDoc },
        { label: 'Solarize', run: () => actions.applyFilterNow({ kind: 'solarize', radius: 1 }), disabled: !hasDoc },
        { label: 'Tiles…', run: () => store.set({ dialog: 'tiles' }), disabled: !hasDoc },
        { label: 'Trace Contour…', run: () => store.set({ dialog: 'traceContour' }), disabled: !hasDoc },
        { label: 'Wind…', run: () => store.set({ dialog: 'wind' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Video',
      disabled: !hasDoc,
      items: [
        { label: 'De-Interlace…', run: () => actions.openPixelDialog('deInterlace'), disabled: !hasDoc },
        { label: 'NTSC Colors', run: () => actions.applyFilter({ kind: 'ntsc_colors', radius: 1 }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Other',
      disabled: !hasDoc,
      items: [
        { label: 'Custom…', run: () => store.set({ dialog: 'custom' }), disabled: !hasDoc },
        { label: 'High Pass…', run: () => store.set({ dialog: 'highPass' }), disabled: !hasDoc },
        { label: 'HSB/HSL…', run: () => store.set({ dialog: 'hsbHsl' }), disabled: !hasDoc },
        { label: 'Maximum…', run: () => store.set({ dialog: 'maximum' }), disabled: !hasDoc },
        { label: 'Minimum…', run: () => store.set({ dialog: 'minimum' }), disabled: !hasDoc },
        { label: 'Offset…', run: () => store.set({ dialog: 'offset' }), disabled: !hasDoc },
      ],
    },
  ]
}
