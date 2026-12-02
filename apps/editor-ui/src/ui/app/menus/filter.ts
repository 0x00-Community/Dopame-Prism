import * as actions from '../../../actions/index.ts'
import { CONVERTIBLE } from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function filterMenu({ hasDoc }: MenuContext): MenuEntry[] {
  return [
    {
      id: 'filter.lastFilter',
      label: store.state.lastFilter ? actions.filterLabel(store.state.lastFilter.filter.kind) : 'Last Filter',
      keys: '⌃⌘F',
      run: actions.applyLastFilter,
      disabled: !hasDoc || !store.state.lastFilter,
    },
    'separator',
    { id: 'filter.filterGallery', label: 'Filter Gallery…', run: () => actions.openPixelDialog('filterGallery'), disabled: !hasDoc },
    { id: 'filter.cameraRawFilter', label: 'Camera Raw Filter…', keys: '⇧⌘A', run: () => actions.openPixelDialog('cameraRaw'), disabled: !hasDoc },
    { id: 'filter.lensCorrection', label: 'Lens Correction…', keys: '⇧⌘R', run: () => actions.openPixelDialog('lensCorrection'), disabled: !hasDoc },
    {
      id: 'filter.convertForSmartFilters',
      label: 'Convert for Smart Filters',
      run: () => actions.convertToSmartObject(),
      disabled: !CONVERTIBLE.has(store.doc?.activeLayer?.kind ?? ''),
    },
    'separator',
    { id: 'filter.liquify', label: 'Liquify…', keys: '⇧⌘X', run: actions.openLiquify, disabled: !hasDoc },
    'separator',
    {
      label: 'Blur Gallery',
      disabled: !hasDoc,
      items: [
        { id: 'filter.blurGallery.fieldBlur', label: 'Field Blur…', run: actions.beginFieldBlur, disabled: !hasDoc },
        { id: 'filter.blurGallery.irisBlur', label: 'Iris Blur…', run: actions.beginIrisBlur, disabled: !hasDoc },
        { id: 'filter.blurGallery.tiltShift', label: 'Tilt-Shift…', run: actions.beginTiltShift, disabled: !hasDoc },
      ],
    },
    {
      label: 'Blur',
      disabled: !hasDoc,
      items: [
        { id: 'filter.blur.average', label: 'Average', run: () => actions.applyFilter({ kind: 'average', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.blur.blur', label: 'Blur', run: () => actions.applyFilterNow({ kind: 'blur', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.blur.blurMore', label: 'Blur More', run: () => actions.applyFilterNow({ kind: 'blur_more', radius: 1 }), disabled: !hasDoc },
        'separator',
        { id: 'filter.blur.boxBlur', label: 'Box Blur…', run: () => store.set({ dialog: 'boxBlur' }), disabled: !hasDoc },
        { id: 'filter.blur.gaussianBlur', label: 'Gaussian Blur…', run: () => store.set({ dialog: 'gaussianBlur' }), disabled: !hasDoc },
        { id: 'filter.blur.lensBlur', label: 'Lens Blur…', run: () => actions.openPixelDialog('lensBlur'), disabled: !hasDoc },
        { id: 'filter.blur.motionBlur', label: 'Motion Blur…', run: () => store.set({ dialog: 'motionBlur' }), disabled: !hasDoc },
        { id: 'filter.blur.radialBlur', label: 'Radial Blur…', run: () => actions.openPixelDialog('radialBlur'), disabled: !hasDoc },
        { id: 'filter.blur.shapeBlur', label: 'Shape Blur…', run: () => actions.openPixelDialog('shapeBlur'), disabled: !hasDoc },
        { id: 'filter.blur.smartBlur', label: 'Smart Blur…', run: () => actions.openPixelDialog('smartBlur'), disabled: !hasDoc },
        { id: 'filter.blur.surfaceBlur', label: 'Surface Blur…', run: () => store.set({ dialog: 'surfaceBlur' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Distort',
      disabled: !hasDoc,
      items: [
        { id: 'filter.distort.displace', label: 'Displace…', run: () => actions.openPixelDialog('displace'), disabled: !hasDoc },
        { id: 'filter.distort.pinch', label: 'Pinch…', run: () => store.set({ dialog: 'pinch' }), disabled: !hasDoc },
        { id: 'filter.distort.polarCoordinates', label: 'Polar Coordinates…', run: () => store.set({ dialog: 'polar' }), disabled: !hasDoc },
        { id: 'filter.distort.ripple', label: 'Ripple…', run: () => store.set({ dialog: 'ripple' }), disabled: !hasDoc },
        { id: 'filter.distort.shear', label: 'Shear…', run: () => actions.openPixelDialog('shear'), disabled: !hasDoc },
        { id: 'filter.distort.spherize', label: 'Spherize…', run: () => store.set({ dialog: 'spherize' }), disabled: !hasDoc },
        { id: 'filter.distort.twirl', label: 'Twirl…', run: () => store.set({ dialog: 'twirl' }), disabled: !hasDoc },
        { id: 'filter.distort.wave', label: 'Wave…', run: () => store.set({ dialog: 'wave' }), disabled: !hasDoc },
        { id: 'filter.distort.zigZag', label: 'ZigZag…', run: () => store.set({ dialog: 'zigzag' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Noise',
      disabled: !hasDoc,
      items: [
        { id: 'filter.noise.addNoise', label: 'Add Noise…', run: () => store.set({ dialog: 'addNoise' }), disabled: !hasDoc },
        { id: 'filter.noise.despeckle', label: 'Despeckle', run: () => actions.applyFilterNow({ kind: 'despeckle', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.noise.dustAndScratches', label: 'Dust & Scratches…', run: () => store.set({ dialog: 'dustScratches' }), disabled: !hasDoc },
        { id: 'filter.noise.median', label: 'Median…', run: () => store.set({ dialog: 'median' }), disabled: !hasDoc },
        { id: 'filter.noise.reduceNoise', label: 'Reduce Noise…', run: () => actions.openPixelDialog('reduceNoise'), disabled: !hasDoc },
      ],
    },
    {
      label: 'Pixelate',
      disabled: !hasDoc,
      items: [
        { id: 'filter.pixelate.colorHalftone', label: 'Color Halftone…', run: () => actions.openPixelDialog('colorHalftone'), disabled: !hasDoc },
        { id: 'filter.pixelate.crystallize', label: 'Crystallize…', run: () => store.set({ dialog: 'crystallize' }), disabled: !hasDoc },
        { id: 'filter.pixelate.facet', label: 'Facet', run: () => actions.applyFilterNow({ kind: 'facet', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.pixelate.fragment', label: 'Fragment', run: () => actions.applyFilterNow({ kind: 'fragment', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.pixelate.mezzotint', label: 'Mezzotint…', run: () => actions.openPixelDialog('mezzotint'), disabled: !hasDoc },
        { id: 'filter.pixelate.mosaic', label: 'Mosaic…', run: () => store.set({ dialog: 'mosaic' }), disabled: !hasDoc },
        { id: 'filter.pixelate.pointillize', label: 'Pointillize…', run: () => store.set({ dialog: 'pointillize' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Render',
      disabled: !hasDoc,
      items: [
        { id: 'filter.render.clouds', label: 'Clouds', run: () => actions.renderClouds(false), disabled: !hasDoc },
        { id: 'filter.render.differenceClouds', label: 'Difference Clouds', run: () => actions.renderClouds(true), disabled: !hasDoc },
        { id: 'filter.render.lensFlare', label: 'Lens Flare…', run: () => store.set({ dialog: 'lensFlare' }), disabled: !hasDoc },
        { id: 'filter.render.lightingEffects', label: 'Lighting Effects…', run: () => actions.openPixelDialog('lightingEffects'), disabled: !hasDoc },
        { id: 'filter.render.fibers', label: 'Fibers…', run: () => store.set({ dialog: 'fibers' }), disabled: !hasDoc },
        { id: 'filter.render.flame', label: 'Flame…', run: () => actions.openPixelDialog('flame'), disabled: !hasDoc },
        { id: 'filter.render.pictureFrame', label: 'Picture Frame…', run: () => actions.openPixelDialog('pictureFrame'), disabled: !hasDoc },
        { id: 'filter.render.tree', label: 'Tree…', run: () => actions.openPixelDialog('tree'), disabled: !hasDoc },
      ],
    },
    {
      label: 'Sharpen',
      disabled: !hasDoc,
      items: [
        { id: 'filter.sharpen.sharpen', label: 'Sharpen', run: () => actions.applyFilterNow({ kind: 'sharpen', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.sharpen.sharpenEdges', label: 'Sharpen Edges', run: () => actions.applyFilter({ kind: 'sharpen_edges', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.sharpen.sharpenMore', label: 'Sharpen More', run: () => actions.applyFilterNow({ kind: 'sharpen_more', radius: 1 }), disabled: !hasDoc },
        'separator',
        { id: 'filter.sharpen.smartSharpen', label: 'Smart Sharpen…', run: () => actions.openPixelDialog('smartSharpen'), disabled: !hasDoc },
        { id: 'filter.sharpen.unsharpMask', label: 'Unsharp Mask…', run: () => store.set({ dialog: 'unsharpMask' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Stylize',
      disabled: !hasDoc,
      items: [
        { id: 'filter.stylize.diffuse', label: 'Diffuse', run: () => actions.applyFilterNow({ kind: 'diffuse', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.stylize.emboss', label: 'Emboss…', run: () => store.set({ dialog: 'emboss' }), disabled: !hasDoc },
        { id: 'filter.stylize.extrude', label: 'Extrude…', run: () => actions.openPixelDialog('extrude'), disabled: !hasDoc },
        { id: 'filter.stylize.findEdges', label: 'Find Edges', run: () => actions.applyFilter({ kind: 'find_edges', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.stylize.oilPaint', label: 'Oil Paint…', run: () => actions.openPixelDialog('oilPaint'), disabled: !hasDoc },
        { id: 'filter.stylize.solarize', label: 'Solarize', run: () => actions.applyFilterNow({ kind: 'solarize', radius: 1 }), disabled: !hasDoc },
        { id: 'filter.stylize.tiles', label: 'Tiles…', run: () => store.set({ dialog: 'tiles' }), disabled: !hasDoc },
        { id: 'filter.stylize.traceContour', label: 'Trace Contour…', run: () => store.set({ dialog: 'traceContour' }), disabled: !hasDoc },
        { id: 'filter.stylize.wind', label: 'Wind…', run: () => store.set({ dialog: 'wind' }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Video',
      disabled: !hasDoc,
      items: [
        { id: 'filter.video.deInterlace', label: 'De-Interlace…', run: () => actions.openPixelDialog('deInterlace'), disabled: !hasDoc },
        { id: 'filter.video.nTSCColors', label: 'NTSC Colors', run: () => actions.applyFilter({ kind: 'ntsc_colors', radius: 1 }), disabled: !hasDoc },
      ],
    },
    {
      label: 'Other',
      disabled: !hasDoc,
      items: [
        { id: 'filter.other.custom', label: 'Custom…', run: () => store.set({ dialog: 'custom' }), disabled: !hasDoc },
        { id: 'filter.other.highPass', label: 'High Pass…', run: () => store.set({ dialog: 'highPass' }), disabled: !hasDoc },
        { id: 'filter.other.hSBHSL', label: 'HSB/HSL…', run: () => store.set({ dialog: 'hsbHsl' }), disabled: !hasDoc },
        { id: 'filter.other.maximum', label: 'Maximum…', run: () => store.set({ dialog: 'maximum' }), disabled: !hasDoc },
        { id: 'filter.other.minimum', label: 'Minimum…', run: () => store.set({ dialog: 'minimum' }), disabled: !hasDoc },
        { id: 'filter.other.offset', label: 'Offset…', run: () => store.set({ dialog: 'offset' }), disabled: !hasDoc },
      ],
    },
  ]
}
