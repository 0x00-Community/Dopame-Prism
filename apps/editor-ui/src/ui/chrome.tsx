import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { clearGuides } from '../core/guides.ts'
import { ADJUST_LABELS, LAYER_ADJUSTMENTS } from '../core/adjustments.ts'
import { STYLE_PAGES } from '../core/styles.ts'
import { GRADIENT_KINDS, GRADIENT_PRESETS, gradientStops, gradientSwatch, type GradientPreset } from '../core/gradient.ts'
import { rgbToHex, store, useApp, useDoc, type SelectionMode, type ToolId } from '../core/store.ts'
import { Dropdown, Field, Icon, ImageCanvas, Slider, type IconName } from './widgets.tsx'
import { FONTS, fontString, parseFont } from '../tools/text.ts'

interface MenuItem {
  readonly label: string
  readonly keys?: string
  readonly run?: () => void
  readonly disabled?: boolean
  readonly check?: boolean
  readonly items?: readonly MenuEntry[]
}

type MenuEntry = MenuItem | 'separator'

function menus(): Array<[string, MenuEntry[]]> {
  const hasDoc = store.doc !== null
  const hasSelection = !!store.doc?.selection
  const activeMask = store.doc?.activeLayer?.mask
  const hasMask = !!activeMask
  const maskEnabled = activeMask?.enabled
  const s = store.state
  return [
    [
      'File',
      [
        { label: 'New…', keys: '⌘N', run: () => store.set({ dialog: 'new' }) },
        { label: 'Open…', keys: '⌘O', run: () => void actions.openImage() },
        'separator',
        { label: 'Close', keys: '⌘W', run: () => actions.closeDocument(), disabled: !hasDoc },
        { label: 'Save As…', keys: '⇧⌘S', run: () => void actions.exportImage('psd'), disabled: !hasDoc },
        'separator',
        { label: 'Place Embedded…', run: () => void actions.placeImage(), disabled: !hasDoc },
        { label: 'Export As PNG…', keys: '⌥⇧⌘W', run: () => void actions.exportImage('png'), disabled: !hasDoc },
        { label: 'Export As JPEG…', run: () => void actions.exportImage('jpeg'), disabled: !hasDoc },
      ],
    ],
    [
      'Edit',
      [
        { label: 'Undo', keys: '⌘Z', run: actions.undo, disabled: !hasDoc },
        { label: 'Redo', keys: '⇧⌘Z', run: actions.redo, disabled: !hasDoc },
        { label: actions.fadeTarget() ? `Fade ${actions.fadeTarget()!.label}…` : 'Fade…', keys: '⇧⌘F', run: () => store.set({ dialog: 'fade' }), disabled: !actions.fadeTarget() },
        'separator',
        { label: 'Cut', keys: '⌘X', run: () => void actions.cutSelection(), disabled: !hasSelection },
        { label: 'Copy', keys: '⌘C', run: () => void actions.copySelection(), disabled: !hasDoc },
        { label: 'Copy Merged', keys: '⇧⌘C', run: () => void actions.copySelection(true), disabled: !hasDoc },
        { label: 'Paste', keys: '⌘V', run: actions.paste, disabled: !hasDoc },
        'separator',
        { label: 'Fill…', keys: '⇧F5', run: () => store.set({ dialog: 'fill' }), disabled: !hasDoc },
        { label: 'Define Pattern…', run: () => void actions.definePattern(), disabled: !hasDoc },
        { label: 'Fill with Foreground', keys: '⌥⌫', run: () => actions.fillSelection('fg'), disabled: !hasDoc },
        { label: 'Fill with Background', keys: '⌘⌫', run: () => actions.fillSelection('bg'), disabled: !hasDoc },
        { label: 'Clear', keys: '⌫', run: actions.clearSelection, disabled: !hasDoc },
        { label: 'Stroke…', run: () => store.set({ dialog: 'strokeSelection' }), disabled: !hasSelection },
        'separator',
        { label: 'Free Transform', keys: '⌘T', run: actions.beginTransform, disabled: !hasDoc },
        {
          label: 'Transform',
          disabled: !hasDoc,
          items: [
            { label: 'Scale', run: () => actions.transformMode(null) },
            { label: 'Rotate', run: () => actions.transformMode(null) },
            { label: 'Skew', run: () => actions.transformMode('skew') },
            { label: 'Distort', run: () => actions.transformMode('distort') },
            { label: 'Perspective', run: () => actions.transformMode('perspective') },
            'separator',
            { label: 'Rotate 180°', run: () => actions.transformPreset('180') },
            { label: 'Rotate 90° Clockwise', run: () => actions.transformPreset('cw90') },
            { label: 'Rotate 90° Counter Clockwise', run: () => actions.transformPreset('ccw90') },
            'separator',
            { label: 'Flip Horizontal', run: () => actions.transformPreset('flip_h') },
            { label: 'Flip Vertical', run: () => actions.transformPreset('flip_v') },
          ],
        },
      ],
    ],
    [
      'Image',
      [
        { label: 'Duplicate…', run: () => void actions.duplicateDocument(), disabled: !hasDoc },
        'separator',
        { label: 'Image Size…', keys: '⌥⌘I', run: () => store.set({ dialog: 'imageSize' }), disabled: !hasDoc },
        { label: 'Canvas Size…', keys: '⌥⌘C', run: () => store.set({ dialog: 'canvasSize' }), disabled: !hasDoc },
        {
          label: 'Image Rotation',
          disabled: !hasDoc,
          items: [
            { label: '180°', run: () => actions.rotateImage('180') },
            { label: '90° Clockwise', run: () => actions.rotateImage('cw90') },
            { label: '90° Counter Clockwise', run: () => actions.rotateImage('ccw90') },
            'separator',
            { label: 'Flip Canvas Horizontal', run: () => actions.rotateImage('flip_h') },
            { label: 'Flip Canvas Vertical', run: () => actions.rotateImage('flip_v') },
          ],
        },
        { label: 'Crop', run: actions.cropToSelection, disabled: !hasSelection },
        { label: 'Trim…', run: () => store.set({ dialog: 'trim' }), disabled: !hasDoc },
        'separator',
        {
          label: 'Adjustments',
          disabled: !hasDoc,
          items: [
            { label: 'Brightness/Contrast…', run: () => store.set({ dialog: 'brightnessContrast' }) },
            { label: 'Levels…', keys: '⌘L', run: () => store.set({ dialog: 'levels' }) },
            { label: 'Curves…', keys: '⌘M', run: () => store.set({ dialog: 'curves' }) },
            { label: 'Exposure…', run: () => store.set({ dialog: 'exposure' }) },
            'separator',
            { label: 'Vibrance…', run: () => store.set({ dialog: 'vibrance' }) },
            { label: 'Hue/Saturation…', keys: '⌘U', run: () => store.set({ dialog: 'hueSaturation' }) },
            { label: 'Color Balance…', keys: '⌘B', run: () => store.set({ dialog: 'colorBalance' }) },
            { label: 'Black & White…', keys: '⌥⇧⌘B', run: () => store.set({ dialog: 'blackWhite' }) },
            { label: 'Photo Filter…', run: () => store.set({ dialog: 'photoFilter' }) },
            { label: 'Channel Mixer…', run: () => store.set({ dialog: 'channelMixer' }) },
            'separator',
            { label: 'Invert', keys: '⌘I', run: () => actions.applyAdjust({ kind: 'invert', params: {} }) },
            { label: 'Posterize…', run: () => store.set({ dialog: 'posterize' }) },
            { label: 'Threshold…', run: () => store.set({ dialog: 'threshold' }) },
            { label: 'Gradient Map…', run: () => store.set({ dialog: 'gradientMap' }) },
            { label: 'Selective Color…', run: () => store.set({ dialog: 'selectiveColor' }) },
            'separator',
            { label: 'Desaturate', keys: '⇧⌘U', run: () => actions.applyAdjust({ kind: 'desaturate', params: {} }) },
            { label: 'Replace Color…', run: () => store.set({ dialog: 'replaceColor', colorSamples: [] }) },
            { label: 'Equalize', run: () => actions.autoAdjust('equalize') },
          ],
        },
        'separator',
        { label: 'Auto Tone', keys: '⇧⌘L', run: () => actions.autoAdjust('tone'), disabled: !hasDoc },
        { label: 'Auto Contrast', keys: '⌥⇧⌘L', run: () => actions.autoAdjust('contrast'), disabled: !hasDoc },
        { label: 'Auto Color', keys: '⇧⌘B', run: () => actions.autoAdjust('color'), disabled: !hasDoc },
      ],
    ],
    [
      'Layer',
      [
        { label: 'New Layer', keys: '⇧⌘N', run: actions.newLayer, disabled: !hasDoc },
        { label: 'Duplicate Layer', keys: '⌘J', run: actions.duplicateLayer, disabled: !hasDoc },
        { label: 'Delete Layer', run: () => actions.deleteLayer(), disabled: !hasDoc },
        'separator',
        { label: 'New Group', run: () => actions.groupLayer(true), disabled: !hasDoc },
        { label: 'Group Layers', keys: '⌘G', run: () => actions.groupLayer(), disabled: !hasDoc },
        { label: 'Ungroup Layers', keys: '⇧⌘G', run: actions.ungroupLayer, disabled: store.doc?.activeLayer?.kind !== 'group' },
        { label: store.doc?.activeLayer?.clipped ? 'Release Clipping Mask' : 'Create Clipping Mask', keys: '⌥⌘G', run: actions.toggleClippingMask, disabled: !hasDoc || store.doc?.activeLayer?.kind === 'group' },
        'separator',
        {
          label: 'Layer Style',
          disabled: !hasDoc,
          items: STYLE_PAGES.map((p) => ({ label: `${p.label}…`, run: () => actions.openLayerStyle(p.id) })),
        },
        {
          label: 'New',
          disabled: !hasDoc,
          items: [
            { label: 'Layer…', keys: '⇧⌘N', run: actions.newLayer },
            { label: 'Layer via Copy', keys: '⌘J', run: () => actions.layerViaCopy(false) },
            { label: 'Layer via Cut', keys: '⇧⌘J', run: () => actions.layerViaCopy(true), disabled: !hasSelection },
          ],
        },
        {
          label: 'Arrange',
          disabled: !hasDoc,
          items: [
            { label: 'Bring to Front', keys: '⇧⌘]', run: () => actions.arrangeLayer('front') },
            { label: 'Bring Forward', keys: '⌘]', run: () => actions.arrangeLayer('forward') },
            { label: 'Send Backward', keys: '⌘[', run: () => actions.arrangeLayer('backward') },
            { label: 'Send to Back', keys: '⇧⌘[', run: () => actions.arrangeLayer('back') },
          ],
        },
        {
          label: hasSelection ? 'Align Layers to Selection' : 'Align',
          disabled: !hasDoc,
          items: [
            { label: 'Top Edges', run: () => actions.alignLayers('top') },
            { label: 'Vertical Centers', run: () => actions.alignLayers('vcenter') },
            { label: 'Bottom Edges', run: () => actions.alignLayers('bottom') },
            'separator',
            { label: 'Left Edges', run: () => actions.alignLayers('left') },
            { label: 'Horizontal Centers', run: () => actions.alignLayers('hcenter') },
            { label: 'Right Edges', run: () => actions.alignLayers('right') },
          ],
        },
        {
          label: 'Distribute',
          disabled: (store.doc?.selectedTop.length ?? 0) < 3,
          items: [
            { label: 'Top Edges', run: () => actions.distributeLayers('top') },
            { label: 'Vertical Centers', run: () => actions.distributeLayers('vcenter') },
            { label: 'Bottom Edges', run: () => actions.distributeLayers('bottom') },
            'separator',
            { label: 'Left Edges', run: () => actions.distributeLayers('left') },
            { label: 'Horizontal Centers', run: () => actions.distributeLayers('hcenter') },
            { label: 'Right Edges', run: () => actions.distributeLayers('right') },
          ],
        },
        'separator',
        {
          label: 'New Fill Layer',
          disabled: !hasDoc,
          items: [
            { label: 'Solid Color…', run: () => actions.newFillLayer('solid') },
            { label: 'Gradient…', run: () => actions.newFillLayer('gradient') },
            { label: 'Pattern…', disabled: true },
          ],
        },
        {
          label: 'New Adjustment Layer',
          disabled: !hasDoc,
          items: LAYER_ADJUSTMENTS.map((kind) => ({ label: `${ADJUST_LABELS[kind]}…`, run: () => actions.newAdjustmentLayer(kind) })),
        },
        'separator',
        {
          label: (store.doc?.selectedTop.length ?? 0) > 1 ? 'Merge Layers' : store.doc?.activeLayer?.kind === 'group' ? 'Merge Group' : 'Merge Down',
          keys: '⌘E',
          run: actions.mergeDown,
          disabled: !hasDoc || ((store.doc?.selectedTop.length ?? 0) < 2 && store.doc?.activeLayer?.kind === 'adjustment'),
        },
        { label: 'Merge Visible', keys: '⇧⌘E', run: actions.mergeVisible, disabled: !hasDoc },
        { label: 'Flatten Image', run: actions.flattenImage, disabled: !hasDoc },
        {
          label: store.doc?.activeLayer?.kind === 'shape' ? 'Rasterize Shape' : store.doc?.activeLayer?.kind === 'fill' ? 'Rasterize Fill Content' : 'Rasterize Type',
          run: () => actions.rasterizeType(),
          disabled: !['text', 'shape', 'fill'].includes(store.doc?.activeLayer?.kind ?? ''),
        },
        'separator',
        {
          label: 'Layer Mask',
          disabled: !hasDoc,
          items: [
            { label: 'Reveal All', run: () => actions.addMask('reveal_all'), disabled: hasMask },
            { label: 'Hide All', run: () => actions.addMask('hide_all'), disabled: hasMask },
            { label: 'Reveal Selection', run: () => actions.addMask('selection'), disabled: hasMask || !hasSelection },
            { label: 'Hide Selection', run: () => actions.addMask('selection_inverse'), disabled: hasMask || !hasSelection },
            'separator',
            { label: 'Delete', run: () => actions.deleteMask(), disabled: !hasMask },
            { label: 'Apply', run: () => actions.applyMask(), disabled: !hasMask || store.doc?.activeLayer?.kind === 'group' },
            'separator',
            {
              label: maskEnabled === false ? 'Enable' : 'Disable',
              run: () => store.doc && actions.enableMask(store.doc.activeLayerId, maskEnabled === false),
              disabled: !hasMask,
            },
          ],
        },
      ],
    ],
    [
      'Select',
      [
        { label: 'All', keys: '⌘A', run: actions.selectAll, disabled: !hasDoc },
        { label: 'Deselect', keys: '⌘D', run: actions.deselect, disabled: !hasSelection },
        { label: 'Reselect', keys: '⇧⌘D', run: actions.reselect, disabled: !store.doc?.canReselect },
        { label: 'Inverse', keys: '⇧⌘I', run: actions.invertSelection, disabled: !hasSelection },
        'separator',
        { label: 'Color Range…', run: () => store.set({ dialog: 'colorRange', colorSamples: [] }), disabled: !hasDoc },
        'separator',
        {
          label: 'Modify',
          disabled: !hasSelection,
          items: [
            ...(['border', 'smooth', 'expand', 'contract'] as const).map((kind) => ({
              label: `${kind[0]!.toUpperCase()}${kind.slice(1)}…`,
              run: () => store.set({ dialog: 'modifySelection', modifyKind: kind }),
              disabled: !hasSelection,
            })),
            { label: 'Feather…', keys: '⇧F6', run: () => store.set({ dialog: 'feather' }), disabled: !hasSelection },
          ],
        },
        { label: 'Grow', run: () => actions.growSelection(false), disabled: !hasSelection },
        { label: 'Similar', run: () => actions.growSelection(true), disabled: !hasSelection },
        { label: 'Transform Selection', run: actions.beginTransformSelection, disabled: !hasSelection || !!store.doc?.quickMask },
        'separator',
        { label: 'Select and Mask…', keys: '⌥⌘R', disabled: true },
        'separator',
        { label: 'Edit in Quick Mask Mode', keys: 'Q', check: !!store.doc?.quickMask, run: actions.toggleQuickMask, disabled: !hasDoc },
        'separator',
        { label: 'Load Selection…', run: () => store.set({ dialog: 'loadSelection' }), disabled: !store.doc || store.doc.quickMask !== null || !store.doc.channels.some((c) => !c.quick_mask) },
        { label: 'Save Selection…', run: () => store.set({ dialog: 'saveSelection' }), disabled: !hasSelection || !!store.doc?.quickMask },
      ],
    ],
    [
      'Filter',
      [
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
            { label: 'Motion Blur…', run: () => store.set({ dialog: 'motionBlur' }), disabled: !hasDoc },
          ],
        },
        {
          label: 'Distort',
          disabled: !hasDoc,
          items: [
            { label: 'Pinch…', run: () => store.set({ dialog: 'pinch' }), disabled: !hasDoc },
            { label: 'Polar Coordinates…', run: () => store.set({ dialog: 'polar' }), disabled: !hasDoc },
            { label: 'Ripple…', run: () => store.set({ dialog: 'ripple' }), disabled: !hasDoc },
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
          ],
        },
        {
          label: 'Pixelate',
          disabled: !hasDoc,
          items: [
            { label: 'Crystallize…', run: () => store.set({ dialog: 'crystallize' }), disabled: !hasDoc },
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
            { label: 'Fibers…', run: () => store.set({ dialog: 'fibers' }), disabled: !hasDoc },
          ],
        },
        {
          label: 'Sharpen',
          disabled: !hasDoc,
          items: [
            { label: 'Sharpen', run: () => actions.applyFilterNow({ kind: 'sharpen', radius: 1 }), disabled: !hasDoc },
            { label: 'Sharpen More', run: () => actions.applyFilterNow({ kind: 'sharpen_more', radius: 1 }), disabled: !hasDoc },
            'separator',
            { label: 'Unsharp Mask…', run: () => store.set({ dialog: 'unsharpMask' }), disabled: !hasDoc },
          ],
        },
        {
          label: 'Stylize',
          disabled: !hasDoc,
          items: [
            { label: 'Diffuse', run: () => actions.applyFilterNow({ kind: 'diffuse', radius: 1 }), disabled: !hasDoc },
            { label: 'Emboss…', run: () => store.set({ dialog: 'emboss' }), disabled: !hasDoc },
            { label: 'Find Edges', run: () => actions.applyFilter({ kind: 'find_edges', radius: 1 }), disabled: !hasDoc },
            { label: 'Solarize', run: () => actions.applyFilterNow({ kind: 'solarize', radius: 1 }), disabled: !hasDoc },
            { label: 'Tiles…', run: () => store.set({ dialog: 'tiles' }), disabled: !hasDoc },
            { label: 'Trace Contour…', run: () => store.set({ dialog: 'traceContour' }), disabled: !hasDoc },
            { label: 'Wind…', run: () => store.set({ dialog: 'wind' }), disabled: !hasDoc },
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
      ],
    ],
    [
      'View',
      [
        { label: 'Zoom In', keys: '⌘+', run: () => actions.zoomAt(2), disabled: !hasDoc },
        { label: 'Zoom Out', keys: '⌘−', run: () => actions.zoomAt(0.5), disabled: !hasDoc },
        { label: 'Fit on Screen', keys: '⌘0', run: () => actions.fit(), disabled: !hasDoc },
        { label: '100%', keys: '⌘1', run: actions.actualPixels, disabled: !hasDoc },
        { label: 'Rulers', keys: '⌘R', check: s.rulers, run: () => store.set({ rulers: !s.rulers }) },
        'separator',
        { label: 'Guides', keys: '⌘;', check: s.showGuides, run: () => store.set({ showGuides: !s.showGuides }) },
        { label: 'Snap', keys: '⇧⌘;', check: s.snap, run: () => store.set({ snap: !s.snap }) },
        { label: 'Grid', keys: "⌘'", check: s.showGrid, run: () => store.set({ showGrid: !s.showGrid }), disabled: !hasDoc },
        { label: 'Snap to Grid', check: s.snapGrid, run: () => store.set({ snapGrid: !s.snapGrid }) },
        { label: 'Lock Guides', keys: '⌥⌘;', check: s.lockGuides, run: () => store.set({ lockGuides: !s.lockGuides }) },
        { label: 'Clear Guides', run: () => store.doc && clearGuides(store.doc), disabled: !hasDoc },
        { label: 'New Guide…', run: () => store.set({ dialog: 'newGuide' }), disabled: !hasDoc },
        'separator',
        { label: 'Performance HUD', check: s.hud, run: () => store.set({ hud: !s.hud }) },
      ],
    ],
    [
      'Window',
      [
        { label: 'Color', check: s.panels.color, run: () => store.set({ panels: { ...s.panels, color: !s.panels.color } }) },
        { label: 'Properties', check: s.panels.properties, run: () => store.set({ panels: { ...s.panels, properties: !s.panels.properties } }) },
        { label: 'Layers', check: s.panels.layers, run: () => store.set({ panels: { ...s.panels, layers: !s.panels.layers } }) },
        { label: 'History', check: s.panels.history, run: () => store.set({ panels: { ...s.panels, history: !s.panels.history } }) },
        { label: 'Histogram', check: s.panels.histogram, run: () => store.set({ panels: { ...s.panels, histogram: !s.panels.histogram } }) },
        { label: 'Info', keys: 'F8', check: s.panels.info, run: () => store.set({ panels: { ...s.panels, info: !s.panels.info } }) },
        { label: 'Navigator', check: s.panels.navigator, run: () => store.set({ panels: { ...s.panels, navigator: !s.panels.navigator } }) },
      ],
    ],
    ['Help', [{ label: 'About Dopame PS', run: () => store.set({ dialog: 'about' }) }, 'separator', { label: 'Benchmark: Reload Layers ×10', run: () => void actions.benchmarkReload(10), disabled: !hasDoc }]],
  ]
}

function MenuList({ items, sub }: { items: readonly MenuEntry[]; sub?: boolean }) {
  const [hover, setHover] = useState<string | null>(null)
  return (
    <div className={sub ? 'menu-list submenu' : 'menu-list'}>
      {items.map((item, i) =>
        item === 'separator' ? (
          <div key={i} className="menu-separator" />
        ) : (
          <div
            key={item.label}
            className={[item.disabled ? 'menu-item disabled' : 'menu-item', item.items && hover === item.label ? 'open' : ''].join(' ')}
            onPointerEnter={() => setHover(item.label)}
            onPointerUp={() => {
              if (item.disabled || item.items) return
              store.set({ menu: null })
              item.run?.()
            }}
          >
            <span className="menu-check">{item.check ? '✓' : ''}</span>
            <span className="menu-label">{item.label}</span>
            <span className="menu-keys">{item.items ? '▸' : (item.keys ?? '')}</span>
            {item.items && !item.disabled && hover === item.label ? <MenuList items={item.items} sub /> : null}
          </div>
        ),
      )}
    </div>
  )
}

export function MenuBar() {
  const open = useApp((s) => s.menu)
  useApp((s) => s.docs)
  useApp((s) => s.hud)
  useApp((s) => s.panels)
  return (
    <nav className="menubar">
      <span className="app-mark">Dp</span>
      {menus().map(([title, items]) => (
        <div key={title} className="menu-root">
          <span
            className={open === title ? 'menu-title open' : 'menu-title'}
            onPointerDown={() => store.set({ menu: open === title ? null : title })}
            onPointerEnter={() => open && open !== title && store.set({ menu: title })}
          >
            {title}
          </span>
          {open === title ? <MenuList items={items} /> : null}
        </div>
      ))}
      <span className="grow" />
      <span className="menubar-right muted">{useApp((s) => (s.backend ? `${s.backend.runtime} · worker ${s.backend.worker}` : ''))}</span>
    </nav>
  )
}

interface ToolDef {
  readonly id: ToolId
  readonly icon: IconName
  readonly label: string
  readonly key: string
}

const T = {
  move: { id: 'move', icon: 'move', label: 'Move Tool', key: 'V' },
  marquee: { id: 'marquee', icon: 'marquee', label: 'Rectangular Marquee Tool', key: 'M' },
  ellipse: { id: 'ellipse', icon: 'ellipse', label: 'Elliptical Marquee Tool', key: 'M' },
  lasso: { id: 'lasso', icon: 'lasso', label: 'Lasso Tool', key: 'L' },
  polygon: { id: 'polygon', icon: 'polygon', label: 'Polygonal Lasso Tool', key: 'L' },
  quickSelection: { id: 'quickSelection', icon: 'quickSel', label: 'Quick Selection Tool', key: 'W' },
  wand: { id: 'wand', icon: 'wand', label: 'Magic Wand Tool', key: 'W' },
  crop: { id: 'crop', icon: 'crop', label: 'Crop Tool', key: 'C' },
  pen: { id: 'pen', icon: 'pen', label: 'Pen Tool', key: 'P' },
  addAnchor: { id: 'addAnchor', icon: 'plus', label: 'Add Anchor Point Tool', key: 'P' },
  deleteAnchor: { id: 'deleteAnchor', icon: 'minus', label: 'Delete Anchor Point Tool', key: 'P' },
  convertPoint: { id: 'convertPoint', icon: 'chevronUp', label: 'Convert Point Tool', key: 'P' },
  type: { id: 'type', icon: 'type', label: 'Horizontal Type Tool', key: 'T' },
  pathSelect: { id: 'pathSelect', icon: 'pathSelect', label: 'Path Selection Tool', key: 'A' },
  directSelect: { id: 'directSelect', icon: 'directSelect', label: 'Direct Selection Tool', key: 'A' },
  rectangle: { id: 'rectangle', icon: 'rectShape', label: 'Rectangle Tool', key: 'U' },
  roundedRect: { id: 'roundedRect', icon: 'roundRectShape', label: 'Rounded Rectangle Tool', key: 'U' },
  ellipseShape: { id: 'ellipseShape', icon: 'ellipseShape', label: 'Ellipse Tool', key: 'U' },
  eyedropper: { id: 'eyedropper', icon: 'eyedropper', label: 'Eyedropper Tool', key: 'I' },
  colorSampler: { id: 'colorSampler', icon: 'sampler', label: 'Color Sampler Tool', key: 'I' },
  ruler: { id: 'ruler', icon: 'ruler', label: 'Ruler Tool', key: 'I' },
  brush: { id: 'brush', icon: 'brush', label: 'Brush Tool', key: 'B' },
  spotHealing: { id: 'spotHealing', icon: 'sparkles', label: 'Spot Healing Brush Tool', key: 'J' },
  healing: { id: 'healing', icon: 'bandage', label: 'Healing Brush Tool', key: 'J' },
  cloneStamp: { id: 'cloneStamp', icon: 'stamp', label: 'Clone Stamp Tool', key: 'S' },
  historyBrush: { id: 'historyBrush', icon: 'history', label: 'History Brush Tool', key: 'Y' },
  dodge: { id: 'dodge', icon: 'sunDim', label: 'Dodge Tool', key: 'O' },
  burn: { id: 'burn', icon: 'flame', label: 'Burn Tool', key: 'O' },
  sponge: { id: 'sponge', icon: 'blend', label: 'Sponge Tool', key: 'O' },
  // Photoshop gives the Blur group no default shortcut.
  blur: { id: 'blur', icon: 'droplet', label: 'Blur Tool', key: '' },
  sharpen: { id: 'sharpen', icon: 'triangle', label: 'Sharpen Tool', key: '' },
  smudge: { id: 'smudge', icon: 'pointer', label: 'Smudge Tool', key: '' },
  eraser: { id: 'eraser', icon: 'eraser', label: 'Eraser Tool', key: 'E' },
  backgroundEraser: { id: 'backgroundEraser', icon: 'eraser', label: 'Background Eraser Tool', key: 'E' },
  magicEraser: { id: 'magicEraser', icon: 'wand', label: 'Magic Eraser Tool', key: 'E' },
  gradient: { id: 'gradient', icon: 'gradient', label: 'Gradient Tool', key: 'G' },
  bucket: { id: 'bucket', icon: 'bucket', label: 'Paint Bucket Tool', key: 'G' },
  hand: { id: 'hand', icon: 'hand', label: 'Hand Tool', key: 'H' },
  zoom: { id: 'zoom', icon: 'zoom', label: 'Zoom Tool', key: 'Z' },
} as const satisfies Record<string, ToolDef>

export const GROUPS: ReadonlyArray<{ readonly key: string; readonly tools: readonly ToolDef[] } | 'separator'> = [
  { key: 'move', tools: [T.move] },
  { key: 'marquee', tools: [T.marquee, T.ellipse] },
  { key: 'lasso', tools: [T.lasso, T.polygon] },
  { key: 'wand', tools: [T.quickSelection, T.wand] },
  { key: 'crop', tools: [T.crop] },
  'separator',
  { key: 'eyedropper', tools: [T.eyedropper, T.colorSampler, T.ruler] },
  { key: 'heal', tools: [T.spotHealing, T.healing] },
  { key: 'brush', tools: [T.brush] },
  { key: 'clone', tools: [T.cloneStamp] },
  { key: 'historyBrush', tools: [T.historyBrush] },
  { key: 'eraser', tools: [T.eraser, T.backgroundEraser, T.magicEraser] },
  { key: 'fill', tools: [T.gradient, T.bucket] },
  { key: 'blur', tools: [T.blur, T.sharpen, T.smudge] },
  { key: 'dodge', tools: [T.dodge, T.burn, T.sponge] },
  'separator',
  { key: 'pen', tools: [T.pen, T.addAnchor, T.deleteAnchor, T.convertPoint] },
  { key: 'type', tools: [T.type] },
  { key: 'pathSel', tools: [T.pathSelect, T.directSelect] },
  { key: 'shape', tools: [T.rectangle, T.roundedRect, T.ellipseShape] },
  'separator',
  { key: 'hand', tools: [T.hand] },
  { key: 'zoom', tools: [T.zoom] },
]

export const TOOLS: readonly ToolDef[] = Object.values(T)

export function toolForKey(letter: string, cycle: boolean): ToolId | null {
  for (const group of GROUPS) {
    if (group === 'separator' || !group.tools[0]!.key || group.tools[0]!.key.toLowerCase() !== letter) continue
    const current = store.state.groupTool[group.key] ?? group.tools[0]!.id
    if (!cycle || group.tools.length === 1) return current
    const index = group.tools.findIndex((t) => t.id === current)
    return group.tools[(index + 1) % group.tools.length]!.id
  }
  return null
}

export function chooseTool(id: ToolId): void {
  const group = GROUPS.find((g) => g !== 'separator' && g.tools.some((t) => t.id === id))
  if (group && group !== 'separator') store.set((s) => ({ groupTool: { ...s.groupTool, [group.key]: id }, flyout: null }))
  actions.setTool(id)
}

export function Toolbar() {
  const tool = useApp((s) => s.tool)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const groupTool = useApp((s) => s.groupTool)
  const flyout = useApp((s) => s.flyout)
  const hold = useRef<ReturnType<typeof setTimeout> | null>(null)
  return (
    <aside className="toolbar">
      <div className="toolbar-grip" />
      {GROUPS.map((group, i) => {
        if (group === 'separator') return <div key={i} className="tool-separator" />
        const shown = group.tools.find((t) => t.id === (groupTool[group.key] ?? group.tools[0]!.id)) ?? group.tools[0]!
        const active = group.tools.some((t) => t.id === tool)
        const many = group.tools.length > 1
        return (
          <div key={group.key} className="tool-slot">
            <button
              className={active ? 'tool active' : 'tool'}
              title={shown.key ? `${shown.label} (${shown.key})` : shown.label}
              aria-label={shown.label}
              onPointerDown={(e) => {
                if (e.button === 2 && many) {
                  store.set({ flyout: group.key })
                  return
                }
                chooseTool(shown.id)
                if (many) hold.current = setTimeout(() => store.set({ flyout: group.key }), 450)
              }}
              onPointerUp={() => {
                if (hold.current) clearTimeout(hold.current)
                hold.current = null
              }}
              onContextMenu={(e) => e.preventDefault()}
            >
              <Icon name={shown.icon} size={17} />
              {many ? <span className="tool-more" /> : null}
            </button>
            {flyout === group.key ? (
              <div className="tool-flyout">
                {group.tools.map((t) => (
                  <div key={t.id} className="tool-flyout-item" onPointerUp={() => chooseTool(t.id)}>
                    <span className="tool-flyout-mark">{t.id === shown.id ? '■' : ''}</span>
                    <Icon name={t.icon} size={15} />
                    <span className="tool-flyout-label">{t.label}</span>
                    <span className="muted">{t.key}</span>
                  </div>
                ))}
              </div>
            ) : null}
          </div>
        )
      })}
      <div className="tool-separator" />
      <div className="color-chips">
        <span className="chip bg" style={{ background: rgbToHex(bg) }} onPointerUp={() => actions.swapColors()} />
        <span className="chip fg" style={{ background: rgbToHex(fg) }} />
        <span className="chip-swap" title="Switch Foreground and Background Colors (X)" onPointerUp={() => actions.swapColors()}>
          <Icon name="swap" size={10} />
        </span>
        <span className="chip-reset" title="Default Foreground and Background Colors (D)" onPointerUp={() => actions.resetColors()}>
          <span />
          <span />
        </span>
      </div>
      <QuickMaskButton />
    </aside>
  )
}

// Below the color chips, as in Photoshop: toggles Quick Mask mode (Q).
function QuickMaskButton() {
  const on = !!useDoc()?.quickMask
  return (
    <button className={on ? 'tool quick-mask active' : 'tool quick-mask'} title="Edit in Quick Mask Mode (Q)" aria-label="Quick Mask" onPointerDown={() => actions.toggleQuickMask()}>
      <span className="quick-mask-icon" />
    </button>
  )
}

export function Check({ label, checked, onChange, disabled }: { label: string; checked: boolean; onChange?: (v: boolean) => void; disabled?: boolean }) {
  return (
    <span className={disabled ? 'check disabled' : 'check'} onPointerUp={() => !disabled && onChange?.(!checked)}>
      <span className={checked ? 'check-box on' : 'check-box'}>{checked ? '✓' : ''}</span>
      <span>{label}</span>
    </span>
  )
}

// The brush tip as the worker draws one dab (protocol §5), grey on light.
function tipPixels(n: number, b: { hardness: number; angle: number; roundness: number }): Uint8ClampedArray {
  const data = new Uint8ClampedArray(n * n * 4)
  const r = n / 2 - 2
  const inner = Math.min(b.hardness, Math.max(0, 1 - 1 / r))
  const a = (b.angle * Math.PI) / 180
  const cs = Math.cos(a)
  const sn = Math.sin(a)
  for (let y = 0; y < n; y++) {
    for (let x = 0; x < n; x++) {
      const dx = x + 0.5 - n / 2
      const dy = y + 0.5 - n / 2
      const u = dx * cs - dy * sn
      const v = (dx * sn + dy * cs) / b.roundness
      const d = Math.hypot(u, v) / r
      const t = (d - inner) / (1 - inner)
      const k = d >= 1 ? 0 : d <= inner ? 1 : 1 - t * t * (3 - 2 * t)
      const i = (y * n + x) * 4
      const g = 235 - k * 235
      data[i] = data[i + 1] = data[i + 2] = g
      data[i + 3] = 255
    }
  }
  return data
}

// Photoshop's Brush Preset picker: Size, Hardness and the tip's Angle / Roundness,
// plus Spacing (from the Brush Settings panel).
function BrushPicker({ brush }: { brush: { size: number; hardness: number; angle: number; roundness: number; spacing: number } }) {
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLSpanElement>(null)
  useEffect(() => {
    if (!open) return
    const close = (e: PointerEvent) => {
      if (ref.current && !ref.current.contains(e.target as Node)) setOpen(false)
    }
    window.addEventListener('pointerdown', close)
    return () => window.removeEventListener('pointerdown', close)
  }, [open])
  return (
    <span className="brush-picker" ref={ref}>
      <span className={open ? 'brush-preview open' : 'brush-preview'} title="Click to open the Brush Preset picker" onPointerDown={() => setOpen(!open)}>
        <ImageCanvas width={22} height={22} data={tipPixels(22, brush)} />
        <span className="mono">{brush.size}</span>
        <Icon name="chevronDown" size={10} />
      </span>
      {open ? (
        <div className="brush-popover">
          <div className="brush-popover-tip">
            <ImageCanvas width={96} height={96} data={tipPixels(96, brush)} />
          </div>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={150} />
          </Field>
          <Field label="Hardness:">
            <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={150} />
          </Field>
          <Field label="Angle:">
            <Slider value={brush.angle} min={-180} max={180} format={(v) => `${v}°`} onChange={(v) => actions.adjustBrush({ angle: v })} width={150} />
          </Field>
          <Field label="Roundness:">
            <Slider value={Math.round(brush.roundness * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ roundness: v / 100 })} width={150} />
          </Field>
          <Field label="Spacing:">
            <Slider value={Math.round(brush.spacing * 100)} min={1} max={1000} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ spacing: v / 100 })} width={150} />
          </Field>
        </div>
      ) : null}
    </span>
  )
}

// The Ruler tool's readout (Photoshop's options bar): start point, width / height,
// angle and length; Straighten Layer levels the measured line.
function RulerOptions() {
  const r = useApp((s) => s.ruler)
  const dx = r ? r.x1 - r.x0 : 0
  const dy = r ? r.y1 - r.y0 : 0
  const angle = r ? (Math.atan2(-dy, dx) * 180) / Math.PI : 0
  const fmt = (v: number) => (r ? v.toFixed(1) : '')
  return (
    <>
      <span className="ruler-readout">
        X: <span className="mono">{fmt(r?.x0 ?? 0)}</span> Y: <span className="mono">{fmt(r?.y0 ?? 0)}</span> W: <span className="mono">{fmt(dx)}</span> H: <span className="mono">{fmt(dy)}</span> A: <span className="mono">{r ? `${angle.toFixed(1)}°` : ''}</span> L1: <span className="mono">{fmt(Math.hypot(dx, dy))}</span>
      </span>
      <span className="options-divider" />
      <button className="small" disabled={!r} onPointerUp={() => actions.straightenLayer()}>
        Straighten Layer
      </button>
      <button className="small" disabled={!r} onPointerUp={() => store.set({ ruler: null })}>
        Clear
      </button>
    </>
  )
}

// The options bar's gradient picker: the current gradient, opening the Basics
// presets as Photoshop's Gradient picker does.
function GradientPicker({ preset, reverse, onPick }: { preset: GradientPreset; reverse: boolean; onPick: (p: GradientPreset) => void }) {
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLSpanElement>(null)
  useEffect(() => {
    if (!open) return
    const close = (e: PointerEvent) => {
      if (ref.current && !ref.current.contains(e.target as Node)) setOpen(false)
    }
    window.addEventListener('pointerdown', close)
    return () => window.removeEventListener('pointerdown', close)
  }, [open])
  const [from, to] = gradientStops(preset, reverse, fg, bg)
  return (
    <span className="gradient-picker" ref={ref}>
      <span className={open ? 'gradient-swatch open' : 'gradient-swatch'} title="Click to open the Gradient picker" onPointerDown={() => setOpen(!open)}>
        <ImageCanvas width={96} height={18} data={gradientSwatch(96, 18, from, to, null)} />
        <Icon name="chevronDown" size={10} />
      </span>
      {open ? (
        <div className="gradient-presets">
          <div className="gradient-presets-title">Basics</div>
          {GRADIENT_PRESETS.map(([id, label]) => {
            const [f, t] = gradientStops(id, false, fg, bg)
            return (
              <div
                key={id}
                className={id === preset ? 'gradient-preset selected' : 'gradient-preset'}
                title={label}
                onPointerUp={() => {
                  setOpen(false)
                  onPick(id)
                }}
              >
                <ImageCanvas width={32} height={32} data={gradientSwatch(32, 32, f, t, null)} />
                <span>{label}</span>
              </div>
            )
          })}
        </div>
      ) : null}
    </span>
  )
}

const KIND_ICONS = new Map(GRADIENT_KINDS.map(([k]) => [k, gradientSwatch(18, 18, [0, 0, 0, 255], [255, 255, 255, 255], k)]))

const MODES: ReadonlyArray<readonly [SelectionMode, IconName, string]> = [
  ['replace', 'selNew', 'New selection'],
  ['add', 'selAdd', 'Add to selection (Shift)'],
  ['subtract', 'selSubtract', 'Subtract from selection (Option)'],
  ['intersect', 'selIntersect', 'Intersect with selection (Shift+Option)'],
]

function SelectionModes() {
  const mode = useApp((s) => s.select.mode)
  return (
    <span className="selection-modes">
      {MODES.map(([m, icon, title]) => (
        <span key={m} className={mode === m ? 'active' : ''} title={title} onPointerUp={() => store.set((s) => ({ select: { ...s.select, mode: m } }))}>
          <Icon name={icon} size={13} />
        </span>
      ))}
    </span>
  )
}

export function NumberInput({ value, min, max, unit, onChange }: { value: number; min: number; max: number; unit?: string; onChange: (v: number) => void }) {
  const text = unit ? `${value} ${unit}` : `${value}`
  const commit = (input: HTMLInputElement) => {
    const v = parseFloat(input.value)
    if (Number.isFinite(v)) onChange(Math.min(max, Math.max(min, Math.round(v))))
    else input.value = text
  }
  return (
    <input
      key={value}
      className="number-input"
      defaultValue={text}
      onKeyDown={(e) => {
        e.stopPropagation()
        if (e.key === 'Enter') {
          commit(e.target as HTMLInputElement)
          ;(e.target as HTMLInputElement).blur()
        }
      }}
      onBlur={(e) => commit(e.target)}
    />
  )
}

const STYLES = ['Regular', 'Bold', 'Italic', 'Bold Italic'] as const

function TypeOptions() {
  const t = useApp((s) => s.typeSettings)
  const edit = useApp((s) => s.textEdit)
  const fg = useApp((s) => s.fg)
  const current = edit ? parseFont(edit.spec.font) : { family: t.family, style: t.style }
  const size = edit ? edit.spec.size : t.size
  const align = edit ? edit.spec.align : t.align
  const set = (patch: Partial<typeof t>) => {
    const next = { ...t, ...patch }
    store.set({ typeSettings: next })
    if (store.state.textEdit) {
      actions.updateText({
        font: fontString(patch.family ?? current.family, patch.style ?? current.style),
        ...(patch.size ? { size: patch.size, leading: Math.round(patch.size * 1.2) } : {}),
        ...(patch.align ? { align: patch.align } : {}),
      })
    }
  }
  return (
    <>
      <Dropdown value={current.family} options={FONTS.map((f) => ({ id: f, label: f }))} width={150} onChange={(family) => set({ family })} />
      <Dropdown value={current.style} options={STYLES.map((s) => ({ id: s, label: s }))} width={100} onChange={(style) => set({ style })} />
      <Field label="Size:">
        <NumberInput value={size} min={1} max={2000} unit="px" onChange={(v) => set({ size: v })} />
      </Field>
      <Field label="Anti-aliasing:">
        <span className="field-static">Sharp</span>
      </Field>
      <span className="segmented compact">
        {(['left', 'center', 'right'] as const).map((a) => (
          <span key={a} className={align === a ? 'active' : ''} title={`${a[0]!.toUpperCase()}${a.slice(1)} align text`} onPointerUp={() => set({ align: a })}>
            <Icon name={a === 'left' ? 'alignLeft' : a === 'center' ? 'alignCenter' : 'alignRight'} size={13} />
          </span>
        ))}
      </span>
      <span className="gradient-swatch text-swatch" title="Text color (foreground)" style={{ background: rgbToHex(edit ? edit.spec.color : fg) }} />
      <span className="grow" />
      {edit ? (
        <>
          <button className="small" title="Cancel current edits (Esc)" onPointerUp={() => actions.cancelText()}>
            <Icon name="x" size={13} />
          </button>
          <button className="small primary" title="Commit current edits (⌘Enter)" onPointerUp={() => actions.commitText()}>
            <Icon name="check" size={13} />
          </button>
        </>
      ) : null}
    </>
  )
}

export function OptionsBar() {
  const tool = useApp((s) => s.tool)
  const brush = useApp((s) => (s.tool === 'eraser' || s.tool === 'backgroundEraser' ? s.eraser : s.brush))
  const bge = useApp((s) => s.bgEraser)
  const setBge = (patch: Partial<typeof bge>) => store.set((s) => ({ bgEraser: { ...s.bgEraser, ...patch } }))
  const bucket = useApp((s) => s.bucket)
  const magic = useApp((s) => s.magicEraser)
  const cloneAligned = useApp((s) => s.cloneAligned)
  const tone = useApp((s) => s.tone)
  const focus = useApp((s) => s.focus)
  const cloneSource = useApp((s) => s.cloneSource)
  const gradient = useApp((s) => s.gradient)
  const select = useApp((s) => s.select)
  const crop = useApp((s) => s.crop)
  const wand = useApp((s) => s.wand)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const doc = useDoc()
  const transform = useApp((s) => s.transform)
  const def = TOOLS.find((t) => t.id === tool)
  if (transform) {
    const cx = transform.bounds.x + transform.bounds.w / 2 + transform.tx
    const cy = transform.bounds.y + transform.bounds.h / 2 + transform.ty
    return (
      <div className="options-bar">
        <span className="options-tool" title="Free Transform">
          <Icon name="move" size={16} />
        </span>
        <span className="options-divider" />
        <Field label="X:">
          <span className="field-static">{cx.toFixed(1)} px</span>
        </Field>
        <Field label="Y:">
          <span className="field-static">{cy.toFixed(1)} px</span>
        </Field>
        <span className="options-divider" />
        <Field label="W:">
          <span className="field-static">{(transform.sx * 100).toFixed(1)}%</span>
        </Field>
        <Field label="H:">
          <span className="field-static">{(transform.sy * 100).toFixed(1)}%</span>
        </Field>
        <span className="options-divider" />
        <Field label="∠">
          <span className="field-static">{((transform.angle * 180) / Math.PI).toFixed(1)}°</span>
        </Field>
        <Field label="Interpolation:">
          <span className="field-static">Bicubic</span>
        </Field>
        <span className="grow" />
        <button className="small" title="Cancel transform (Esc)" onPointerUp={() => actions.cancelTransform()}>
          <Icon name="x" size={13} />
        </button>
        <button className="small primary" title="Commit transform (Enter)" onPointerUp={() => actions.commitTransform()}>
          <Icon name="check" size={13} />
        </button>
      </div>
    )
  }
  const setBucket = (patch: Partial<typeof bucket>) => store.set((s) => ({ bucket: { ...s.bucket, ...patch } }))
  const setGradient = (patch: Partial<typeof gradient>) => store.set((s) => ({ gradient: { ...s.gradient, ...patch } }))
  const setSelect = (patch: Partial<typeof select>) => store.set((s) => ({ select: { ...s.select, ...patch } }))
  const setWand = (patch: Partial<typeof wand>) => store.set((s) => ({ wand: { ...s.wand, ...patch } }))
  return (
    <div className="options-bar">
      <span className="options-tool" title={def?.label}>
        {def ? <Icon name={def.icon} size={16} /> : null}
        <Icon name="chevronDown" size={10} />
      </span>
      <span className="options-divider" />
      {tool === 'blur' || tool === 'sharpen' || tool === 'smudge' ? (
        <>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Field label="Hardness:">
            <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={90} />
          </Field>
          <span className="options-divider" />
          <Field label="Mode:">
            <span className="field-static">Normal</span>
          </Field>
          <Field label="Strength:">
            <Slider value={Math.round(focus[tool] * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ focus: { ...s.focus, [tool]: v / 100 } }))} width={90} />
          </Field>
          <Check label="Sample All Layers" checked={false} disabled />
          {tool === 'sharpen' ? <Check label="Protect Detail" checked={false} disabled /> : null}
          {tool === 'smudge' ? <Check label="Finger Painting" checked={focus.finger} onChange={(finger) => store.set((s) => ({ focus: { ...s.focus, finger } }))} /> : null}
        </>
      ) : null}
      {tool === 'dodge' || tool === 'burn' || tool === 'sponge' ? (
        <>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Field label="Hardness:">
            <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={90} />
          </Field>
          <span className="options-divider" />
          {tool === 'sponge' ? (
            <>
              <Field label="Mode:">
                <Dropdown<'saturate' | 'desaturate'>
                  value={tone.sponge}
                  options={[
                    { id: 'desaturate', label: 'Desaturate' },
                    { id: 'saturate', label: 'Saturate' },
                  ]}
                  width={120}
                  onChange={(sponge) => store.set((s) => ({ tone: { ...s.tone, sponge } }))}
                />
              </Field>
              <Field label="Flow:">
                <Slider value={Math.round(tone.spongeFlow * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ tone: { ...s.tone, spongeFlow: v / 100 } }))} width={90} />
              </Field>
            </>
          ) : (
            <>
              <Field label="Range:">
                <Dropdown<'shadows' | 'midtones' | 'highlights'>
                  value={tone.range}
                  options={[
                    { id: 'shadows', label: 'Shadows' },
                    { id: 'midtones', label: 'Midtones' },
                    { id: 'highlights', label: 'Highlights' },
                  ]}
                  width={120}
                  onChange={(range) => store.set((s) => ({ tone: { ...s.tone, range } }))}
                />
              </Field>
              <Field label="Exposure:">
                <Slider value={Math.round(tone.exposure * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ tone: { ...s.tone, exposure: v / 100 } }))} width={90} />
              </Field>
            </>
          )}
        </>
      ) : null}
      {tool === 'brush' || tool === 'eraser' || tool === 'cloneStamp' || tool === 'historyBrush' || tool === 'healing' || tool === 'spotHealing' ? (
        <>
          <BrushPicker brush={brush} />
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Field label="Hardness:">
            <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={90} />
          </Field>
          <span className="options-divider" />
          <Field label="Mode:">
            <span className="field-static">Normal</span>
          </Field>
          <Field label="Opacity:">
            <Slider value={Math.round(brush.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ opacity: v / 100 })} width={90} />
          </Field>
          <Field label="Flow:">
            <Slider value={Math.round(brush.flow * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ flow: v / 100 })} width={90} />
          </Field>
          <span className="options-note muted" title="Platform gap G4: no tablet pressure on this runtime">
            Pressure: n/a
          </span>
          {tool === 'cloneStamp' || tool === 'healing' ? (
            <>
              <span className="options-divider" />
              <Check label="Aligned" checked={cloneAligned} onChange={(v) => store.set({ cloneAligned: v, cloneOffset: null })} />
              <Field label="Sample:">
                <span className="field-static">Current Layer</span>
              </Field>
              <span className="options-note muted">{cloneSource ? `Source ${Math.round(cloneSource.x)}, ${Math.round(cloneSource.y)}` : '⌥-click to define a source point'}</span>
            </>
          ) : null}
        </>
      ) : null}
      {tool === 'backgroundEraser' ? (
        <>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Field label="Sampling:">
            <Dropdown<'continuous' | 'once'> value={bge.sampling} options={[{ id: 'continuous', label: 'Continuous' }, { id: 'once', label: 'Once' }]} width={110} onChange={(sampling) => setBge({ sampling })} />
          </Field>
          <Field label="Limits:">
            <Dropdown<'contiguous' | 'discontiguous'> value={bge.limits} options={[{ id: 'contiguous', label: 'Contiguous' }, { id: 'discontiguous', label: 'Discontiguous' }]} width={130} onChange={(limits) => setBge({ limits })} />
          </Field>
          <Field label="Tolerance:">
            <Slider value={Math.round((bge.tolerance / 255) * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => setBge({ tolerance: Math.round((v / 100) * 255) })} width={90} />
          </Field>
          <Check label="Protect Foreground Color" checked={bge.protect} onChange={(protect) => setBge({ protect })} />
        </>
      ) : null}
      {tool === 'magicEraser' ? (
        <>
          <Field label="Tolerance:">
            <Slider value={magic.tolerance} min={0} max={255} format={(v) => `${v}`} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, tolerance: v } }))} width={90} />
          </Field>
          <Check label="Anti-alias" checked={magic.antialias} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, antialias: v } }))} />
          <Check label="Contiguous" checked={magic.contiguous} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, contiguous: v } }))} />
          <Check label="Sample All Layers" checked={magic.allLayers} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, allLayers: v } }))} />
          <Field label="Opacity:">
            <Slider value={Math.round(magic.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, opacity: v / 100 } }))} width={90} />
          </Field>
        </>
      ) : null}
      {tool === 'bucket' ? (
        <>
          <Field label="Fill:">
            <span className="field-static">Foreground</span>
          </Field>
          <Field label="Mode:">
            <span className="field-static">Normal</span>
          </Field>
          <Field label="Opacity:">
            <Slider value={Math.round(bucket.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => setBucket({ opacity: v / 100 })} width={90} />
          </Field>
          <Field label="Tolerance:">
            <Slider value={bucket.tolerance} min={0} max={255} format={(v) => `${v}`} onChange={(v) => setBucket({ tolerance: v })} width={90} />
          </Field>
          <Check label="Anti-alias" checked={false} disabled />
          <Check label="Contiguous" checked={bucket.contiguous} onChange={(v) => setBucket({ contiguous: v })} />
          <Check label="All Layers" checked={bucket.allLayers} onChange={(v) => setBucket({ allLayers: v })} />
        </>
      ) : null}
      {tool === 'rectangle' || tool === 'roundedRect' || tool === 'ellipseShape' ? (
        <>
          <span className="segmented compact">
            <span className="active" title="Shape layer">Shape</span>
          </span>
          <Field label="Fill:">
            <span className="options-swatch" style={{ background: `rgb(${fg[0]},${fg[1]},${fg[2]})` }} title="New shapes use the foreground color" />
          </Field>
          {tool === 'roundedRect' ? (
            <Field label="Radius:">
              <input
                className="field-number"
                defaultValue={String(store.state.shapeRadius)}
                onChange={(e) => {
                  const v = Number(e.target.value)
                  if (Number.isFinite(v) && v >= 0 && v <= 10000) store.set({ shapeRadius: v })
                }}
                onKeyDown={(e) => e.stopPropagation()}
              />
              <span className="field-unit">px</span>
            </Field>
          ) : null}
          <span className="muted">Shift: square / circle · Option: from the center</span>
        </>
      ) : null}
      {tool === 'gradient' ? (
        <>
          <GradientPicker preset={gradient.preset} reverse={gradient.reverse} onPick={(preset) => setGradient({ preset })} />
          <span className="gradient-kinds">
            {GRADIENT_KINDS.map(([k, label]) => (
              <span key={k} className={gradient.kind === k ? 'active' : ''} title={label} aria-label={label} onPointerUp={() => setGradient({ kind: k })}>
                <ImageCanvas width={18} height={18} data={KIND_ICONS.get(k) ?? null} />
              </span>
            ))}
          </span>
          <span className="options-divider" />
          <Field label="Mode:">
            <span className="field-static">Normal</span>
          </Field>
          <Field label="Opacity:">
            <Slider value={Math.round(gradient.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => setGradient({ opacity: v / 100 })} width={90} />
          </Field>
          <Check label="Reverse" checked={gradient.reverse} onChange={(v) => setGradient({ reverse: v })} />
          <Check label="Dither" checked={false} disabled />
        </>
      ) : null}
      {tool === 'move' ? (
        <>
          <Check label="Auto-Select:" checked={false} disabled />
          <span className="field-static disabled">Layer</span>
          <Check label="Show Transform Controls" checked={false} disabled />
          <span className="options-divider" />
          <span className="muted">Shift constrains to horizontal / vertical</span>
        </>
      ) : null}
      {tool === 'marquee' || tool === 'ellipse' || tool === 'lasso' || tool === 'polygon' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Feather:">
            <NumberInput value={select.feather} min={0} max={250} unit="px" onChange={(v) => setSelect({ feather: v })} />
          </Field>
          <Check label="Anti-alias" checked={tool !== 'marquee' && select.antialias} disabled={tool === 'marquee'} onChange={(v) => setSelect({ antialias: v })} />
          {tool === 'marquee' || tool === 'ellipse' ? (
            <Field label="Style:">
              <span className="field-static">Normal</span>
            </Field>
          ) : null}
          <span className="options-divider" />
          <button className="small" disabled title="Not implemented yet">
            Select and Mask…
          </button>
          {doc?.selection ? <span className="muted">{`${doc.selection.w} × ${doc.selection.h} px`}</span> : null}
        </>
      ) : null}
      {tool === 'type' ? <TypeOptions /> : null}
      {tool === 'crop' ? (
        <>
          <Field label="Ratio:">
            <span className="field-static">Free</span>
          </Field>
          <span className="field-static">{crop ? `${crop.w} × ${crop.h} px` : ''}</span>
          <span className="options-divider" />
          <Check label="Delete Cropped Pixels" checked disabled />
          <span className="grow" />
          <button className="small" title="Cancel the current crop (Esc)" onPointerUp={() => actions.cancelCrop()}>
            <Icon name="x" size={13} />
          </button>
          <button className="small primary" title="Commit the current crop (Enter)" onPointerUp={() => actions.commitCrop()}>
            <Icon name="check" size={13} />
          </button>
        </>
      ) : null}
      {tool === 'quickSelection' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
          <span className="muted">Drag over the area; Option subtracts</span>
        </>
      ) : null}
      {tool === 'wand' ? (
        <>
          <SelectionModes />
          <span className="options-divider" />
          <Field label="Sample Size:">
            <span className="field-static">Point Sample</span>
          </Field>
          <Field label="Tolerance:">
            <NumberInput value={wand.tolerance} min={0} max={255} onChange={(v) => setWand({ tolerance: v })} />
          </Field>
          <Check label="Anti-alias" checked={false} disabled />
          <Check label="Contiguous" checked={wand.contiguous} onChange={(v) => setWand({ contiguous: v })} />
          <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
          <span className="options-divider" />
          <button className="small" disabled title="Not implemented yet">
            Select and Mask…
          </button>
        </>
      ) : null}
      {tool === 'ruler' ? <RulerOptions /> : null}
      {tool === 'colorSampler' ? (
        <>
          <Field label="Sample Size:">
            <span className="field-static">Point Sample</span>
          </Field>
          <button className="small" onPointerUp={() => store.set({ samplers: [] })}>
            Clear All
          </button>
          <span className="muted">Click to add (up to 4) · Option-click to delete · values in Window › Info</span>
        </>
      ) : null}
      {tool === 'eyedropper' ? (
        <>
          <Field label="Sample Size:">
            <span className="field-static">Point Sample</span>
          </Field>
          <Field label="Sample:">
            <span className="field-static">All Layers</span>
          </Field>
        </>
      ) : null}
      {tool === 'zoom' ? (
        <>
          <span className="muted">Click to zoom in · ⌥-click to zoom out</span>
          <span className="options-divider" />
          <button className="small" onPointerUp={() => actions.actualPixels()}>
            100%
          </button>
          <button className="small" onPointerUp={() => actions.fit()}>
            Fit Screen
          </button>
        </>
      ) : null}
      {tool === 'hand' ? (
        <>
          <button className="small" onPointerUp={() => actions.actualPixels()}>
            100%
          </button>
          <button className="small" onPointerUp={() => actions.fit()}>
            Fit Screen
          </button>
        </>
      ) : null}
    </div>
  )
}

const PRESETS: ReadonlyArray<{ label: string; w: number; h: number }> = [
  { label: 'Default Photoshop Size', w: 1920, h: 1080 },
  { label: 'Square 2048', w: 2048, h: 2048 },
  { label: '4K UHD', w: 3840, h: 2160 },
  { label: 'Large 4096', w: 4096, h: 4096 },
  { label: 'Small 800 × 600', w: 800, h: 600 },
]

export function NewDocumentDialog() {
  const [name, setName] = useState(actions.nextUntitled())
  const [w, setW] = useState(1920)
  const [h, setH] = useState(1080)
  const [bg, setBg] = useState<'white' | 'transparent'>('white')
  const latest = useRef({ name, w, h, bg })
  latest.current = { name, w, h, bg }
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Enter') return
      const v = latest.current
      if (v.w < 1 || v.h < 1 || v.w > 8192 || v.h > 8192) return
      e.preventDefault()
      void actions.newDocument(v.name, v.w, v.h, v.bg)
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [])
  return (
    <div className="dialog-backdrop">
      <div className="dialog">
        <div className="dialog-title">New Document</div>
        <div className="dialog-body">
          <div className="preset-list">
            {PRESETS.map((p) => (
              <div
                key={p.label}
                className={p.w === w && p.h === h ? 'preset active' : 'preset'}
                onPointerUp={() => {
                  setW(p.w)
                  setH(p.h)
                }}
              >
                <span>{p.label}</span>
                <span className="muted">
                  {p.w} × {p.h}
                </span>
              </div>
            ))}
          </div>
          <div className="dialog-form">
            <Field label="Name">
              <input value={name} onChange={(e) => setName(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
            </Field>
            <Field label="Width">
              <input value={String(w)} onChange={(e) => setW(Number(e.target.value.replace(/\D/g, '')) || 0)} onKeyDown={(e) => e.stopPropagation()} />
            </Field>
            <Field label="Height">
              <input value={String(h)} onChange={(e) => setH(Number(e.target.value.replace(/\D/g, '')) || 0)} onKeyDown={(e) => e.stopPropagation()} />
            </Field>
            <Field label="Background">
              <span className="segmented">
                <span className={bg === 'white' ? 'active' : ''} onPointerUp={() => setBg('white')}>
                  White
                </span>
                <span className={bg === 'transparent' ? 'active' : ''} onPointerUp={() => setBg('transparent')}>
                  Transparent
                </span>
              </span>
            </Field>
          </div>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={() => store.set({ dialog: null })}>Close</button>
          <button className="primary" disabled={w < 1 || h < 1 || w > 8192 || h > 8192} onPointerUp={() => void actions.newDocument(name, w, h, bg)}>
            Create
          </button>
        </div>
      </div>
    </div>
  )
}

export function AboutDialog() {
  const engine = useApp((s) => s.engine)
  const backend = useApp((s) => s.backend)
  return (
    <div className="dialog-backdrop" onPointerUp={() => store.set({ dialog: null })}>
      <div className="dialog small">
        <div className="dialog-title">Dopame PS</div>
        <div className="dialog-body column">
          <span>Milestone 1 · ARCH-EDIT-001 v1.2.2</span>
          <span className="muted">GPU: {engine?.info.adapter ?? 'none'}</span>
          <span className="muted">Backend: {backend?.runtime ?? '—'}</span>
          <span className="muted">Worker: {backend?.worker ?? '—'}</span>
          <span className="muted">Agent gateway: entry kept, disabled (OS agent interface not exposed)</span>
        </div>
      </div>
    </div>
  )
}
