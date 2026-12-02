import { styleManagementItems } from '../panels/layerMenus.tsx'
import { exportSvg } from '../../actions/svgExport.ts'
import { exportColorLookup } from '../../actions/lutExport.ts'
import { generateImageAssets, generatingFor, toggleGenerateAssets } from '../../actions/imageAssets.ts'
import { copyCss, copySvg } from '../../actions/copyCss.ts'
import { deleteEmptyLayers, flattenAllLayerEffects, flattenAllMasks } from '../../actions/cleanup.ts'
import { PROOF_LABELS, type ProofSetup } from '../../model/colorProfile.ts'
import { ANTIALIAS_MODES, antialiasOf, antialiasPatch } from '../../paint/text.ts'
import { comboMatches, needsModifier, parseKeys } from './shortcuts.ts'
import { pathOf } from '../../model/paths.ts'
import { VIEW_COMMANDS } from '../hooks/dialogNav.ts'
import * as actions from '../../actions/index.ts'
import { bitDepth } from '../../model/colorProfile.ts'
import { guidesFromShape, clearGuides } from '../../actions/guides.ts'
import { ADJUST_LABELS, LAYER_ADJUSTMENTS } from '../../model/adjustments.ts'
import { STYLE_PAGES } from '../../model/styles.ts'
import { store, type SnapTargets } from '../../state/store.ts'
import { CONVERTIBLE } from '../../actions/text.ts'
import { PANEL_ITEMS, panelItem, panelShown, togglePanel } from './panelCommands.ts'
import { EXTRA_ITEMS, extraShown, setAllExtras, toggleExtra } from '../../state/extras.ts'
import { allWorkspaces, applyWorkspace, ESSENTIALS, userWorkspaces } from '../../state/presets/workspaces.ts'
import { cachedCommands } from './commandCache.ts'

export interface MenuItem {
  readonly label: string
  readonly keys?: string
  readonly run?: () => void
  readonly disabled?: boolean
  readonly check?: boolean
  readonly items?: readonly MenuEntry[]
}

export type MenuEntry = MenuItem | 'separator'

export const PANEL_MENUS = 'Panel Menus'

const SNAP_ITEMS: ReadonlyArray<readonly [keyof SnapTargets, string]> = [['guides', 'Guides'], ['grid', 'Grid'], ['layers', 'Layers'], ['bounds', 'Document Bounds']]

export interface Command {
  readonly path: string
  readonly title: string
  readonly label: string
  readonly keys?: string
  readonly defaultKeys?: string
  readonly item: MenuItem
}

function overrideKeys(entries: readonly MenuEntry[], prefix: string, overrides: Readonly<Record<string, string>>): MenuEntry[] {
  return entries.map((e) => {
    if (e === 'separator') return e
    const path = `${prefix}>${e.label}`
    if (e.items) return { ...e, items: overrideKeys(e.items, path, overrides) }
    return path in overrides ? { ...e, keys: overrides[path] || undefined } : e
  })
}

export function menus(): Array<[string, MenuEntry[]]> {
  const overrides = store.state.shortcuts
  return baseMenus().map(([title, items]) => [title, overrideKeys(items, title, overrides)])
}

export const commands = (): Command[] => cachedCommands(buildCommands)

function buildCommands(): Command[] {
  const out: Command[] = []
  const walk = (entries: readonly MenuEntry[], defaults: readonly MenuEntry[], title: string, prefix: string, trail: string) => {
    entries.forEach((e, i) => {
      const d = defaults[i]
      if (e === 'separator' || d === 'separator' || !d) return
      const path = `${prefix}>${e.label}`
      const label = trail ? `${trail} > ${e.label}` : e.label
      if (e.items && d.items) walk(e.items, d.items, title, path, label)
      else if (e.run) out.push({ path, title, label, keys: e.keys, defaultKeys: d.keys, item: e })
    })
  }
  const base = baseMenus()
  menus().forEach(([title, items], i) => walk(items, base[i]![1], title, title, ''))
  return out
}

export function menuCommand(path: string): MenuItem | null {
  return commands().find((c) => c.path === path)?.item ?? null
}

export function menuShortcut(e: KeyboardEvent): MenuItem | null {
  for (const c of commands()) {
    if (!c.keys) continue
    const combo = parseKeys(c.keys)
    if (combo && !needsModifier(combo) && comboMatches(combo, e)) return c.item
  }
  return null
}

export function viewShortcut(e: KeyboardEvent): MenuItem | null {
  for (const c of commands()) {
    if (!c.keys || !VIEW_COMMANDS.includes(c.path)) continue
    const combo = parseKeys(c.keys)
    if (combo && comboMatches(combo, e)) return c.item
  }
  return null
}

function baseMenus(): Array<[string, MenuEntry[]]> {
  const hasDoc = store.doc !== null
  const depth = bitDepth(store.doc?.snapshot.color)
  const hasSelection = !!store.doc?.selection
  const activeMask = store.doc?.activeLayer?.mask
  const hasMask = !!activeMask
  const maskEnabled = activeMask?.enabled
  const activeVector = store.doc?.activeLayer?.vector_mask
  const hasVectorMask = !!activeVector
  const vectorEnabled = activeVector?.enabled
  const s = store.state
  const hasRealPath = !!store.doc?.snapshot.paths?.some((p) => p.id === s.activePath && !p.vector_mask)
  const activePathShape = !!store.doc && !!pathOf(store.doc.snapshot.paths, s.activePath, store.doc.activeLayerId)
  const gray = store.doc?.snapshot.color_mode === 'gray'
  const indexed = store.doc?.snapshot.color_mode === 'indexed'
  const duotone = store.doc?.snapshot.color_mode === 'duotone'
  const bitmap = store.doc?.snapshot.color_mode === 'bitmap'
  const typeLayer = store.doc?.activeLayer?.kind === 'text' ? store.doc.activeLayer : undefined
  return [
    [
      'File',
      [
        { label: 'New…', keys: '⌘N', run: () => store.set({ dialog: 'new' }) },
        { label: 'Open…', keys: '⌘O', run: () => void actions.openImage() },
        'separator',
        { label: 'Close', keys: '⌘W', run: () => actions.closeDocument(), disabled: !hasDoc },
        { label: 'Close All', keys: '⌥⌘W', run: actions.closeAll, disabled: !hasDoc },
        { label: 'Save', keys: '⌘S', run: () => void actions.saveDocument(), disabled: !hasDoc },
        { label: 'Save As…', keys: '⇧⌘S', run: () => void actions.saveDocumentAs(), disabled: !hasDoc },
        { label: 'File Info…', keys: '⌥⇧⌘I', run: () => store.set({ dialog: 'fileInfo' }), disabled: !hasDoc },
        { label: 'Save a Copy…', keys: '⌥⌘S', run: () => store.set({ dialog: 'saveCopy' }), disabled: !hasDoc },
        { label: 'Revert', keys: 'F12', run: actions.revert, disabled: !hasDoc || !store.doc?.historyCursor },
        'separator',
        { label: 'Place Embedded…', run: () => void actions.placeImage(), disabled: !hasDoc },
        { label: 'Export As…', keys: '⌥⇧⌘W', run: () => store.set({ dialog: 'exportAs' }), disabled: !hasDoc },
        { label: 'Quick Export as PNG…', run: () => void actions.exportImage('png'), disabled: !hasDoc },
        { label: 'Export As JPEG…', run: () => void actions.exportImage('jpeg'), disabled: !hasDoc },
        { label: 'Save for Web (Legacy)…', keys: '⌥⇧⌘S', run: () => store.set({ dialog: 'saveForWeb' }), disabled: !hasDoc },
        { label: 'Data Sets as Files…', run: () => store.set({ dialog: 'variables' }), disabled: !hasDoc },
        {
          label: 'Generate',
          disabled: !hasDoc,
          items: [
            { label: 'Image Assets', check: generatingFor(s.activeDoc), run: () => void toggleGenerateAssets() },
            { label: 'Generate Image Assets Once…', run: () => void generateImageAssets() },
          ],
        },
        { label: 'Export as SVG…', run: () => void exportSvg(), disabled: !hasDoc },
        { label: 'Color Lookup Tables…', run: () => void exportColorLookup(), disabled: !hasDoc },
        { label: 'Export Layers to Files…', run: () => store.set({ dialog: 'exportLayers' }), disabled: !hasDoc },
        { label: 'Artboards to Files…', run: () => store.set({ dialog: 'exportArtboards' }), disabled: !hasDoc || actions.artboardCount(store.doc) === 0 },
        'separator',
        {
          label: 'Automate',
          items: [
            { label: 'Batch…', run: () => store.set({ dialog: 'batch' }) },
            { label: 'Conditional Mode Change…', run: () => store.set({ dialog: 'conditionalMode' }), disabled: !hasDoc },
            { label: 'Contact Sheet II…', run: () => store.set({ dialog: 'contactSheet' }) },
            { label: 'Photomerge…', run: () => store.set({ dialog: 'photomerge' }) },
            { label: 'Merge to HDR Pro…', run: () => store.set({ dialog: 'mergeHdr' }) },
            { label: 'Crop and Straighten Photos', run: () => void actions.cropAndStraighten(), disabled: !hasDoc },
            { label: 'Fit Image…', run: () => store.set({ dialog: 'fitImage' }), disabled: !hasDoc },
          ],
        },
        {
          label: 'Scripts',
          items: [
            { label: 'Image Processor…', run: () => store.set({ dialog: 'imageProcessor' }) },
            { label: 'Load Files into Stack…', run: () => store.set({ dialog: 'loadStack' }) },
            { label: 'Delete All Empty Layers', run: () => void deleteEmptyLayers(), disabled: !hasDoc },
            { label: 'Flatten All Layer Effects', run: () => void flattenAllLayerEffects(), disabled: !hasDoc },
            { label: 'Flatten All Masks', run: () => void flattenAllMasks(), disabled: !hasDoc },
            { label: 'Layer Comps to Files…', run: () => store.set({ dialog: 'compsToFiles' }), disabled: (store.doc?.snapshot.comps?.length ?? 0) === 0 },
            { label: 'Statistics…', run: () => store.set({ dialog: 'statistics' }), disabled: (store.doc?.selectedTop.length ?? 0) < 2 },
          ],
        },
      ],
    ],
    [
      'Edit',
      [
        { label: 'Undo', keys: '⌘Z', run: actions.undo, disabled: !hasDoc },
        { label: 'Redo', keys: '⇧⌘Z', run: actions.redo, disabled: !hasDoc },
        { label: 'Toggle Last State', keys: '⌥⌘Z', run: actions.toggleLastState, disabled: !hasDoc },
        { label: actions.fadeTarget() ? `Fade ${actions.fadeTarget()!.label}…` : 'Fade…', keys: '⇧⌘F', run: () => store.set({ dialog: 'fade' }), disabled: !actions.fadeTarget() },
        'separator',
        { label: 'Cut', keys: '⌘X', run: () => void actions.cutSelection(), disabled: !hasSelection },
        { label: 'Copy', keys: '⌘C', run: () => void actions.copySelection(), disabled: !hasDoc },
        { label: 'Copy Merged', keys: '⇧⌘C', run: () => void actions.copySelection(true), disabled: !hasDoc },
        { label: 'Paste', keys: '⌘V', run: () => actions.paste(), disabled: !hasDoc },
        {
          label: 'Paste Special',
          disabled: !hasDoc,
          items: [
            { label: 'Paste in Place', keys: '⇧⌘V', run: () => actions.paste('in_place'), disabled: !hasDoc },
            { label: 'Paste Into', keys: '⌥⇧⌘V', run: () => actions.paste('into'), disabled: !hasDoc || !store.doc?.selection },
            { label: 'Paste Outside', run: () => actions.paste('outside'), disabled: !hasDoc || !store.doc?.selection },
          ],
        },
        'separator',
        { label: 'Fill…', keys: '⇧F5', run: () => store.set({ dialog: 'fill' }), disabled: !hasDoc },
        { label: 'Define Brush Preset…', run: () => store.set({ dialog: 'defineBrush' }), disabled: !hasDoc },
        { label: 'Define Pattern…', run: () => void actions.definePattern(), disabled: !hasDoc },
        'separator',
        {
          label: 'Purge',
          items: [
            { label: 'Clipboard', run: () => actions.askPurge('clipboard'), disabled: !actions.clipboardFull() },
            { label: 'Histories', run: () => actions.askPurge('histories'), disabled: !hasDoc },
            { label: 'All', run: () => actions.askPurge('all'), disabled: !hasDoc && !actions.clipboardFull() },
          ],
        },
        { label: 'Define Custom Shape…', run: () => store.set({ dialog: 'defineShape' }), disabled: !hasDoc || !activePathShape },
        'separator',
        { label: 'Keyboard Shortcuts…', keys: '⌥⇧⌘K', run: () => store.set({ dialog: 'keyboardShortcuts' }) },
        { label: 'Search', keys: '⌘F', run: () => store.set({ dialog: 'search' }) },
        { label: 'Color Settings…', keys: '⇧⌘K', run: () => store.set({ dialog: 'colorSettings' }) },
        { label: 'Preferences…', keys: '⌘K', run: () => store.set({ dialog: 'preferences' }) },
        { label: 'Fill with Foreground', keys: '⌥⌫', run: () => actions.fillSelection('fg'), disabled: !hasDoc },
        { label: 'Fill with Background', keys: '⌘⌫', run: () => actions.fillSelection('bg'), disabled: !hasDoc },
        { label: 'Clear', keys: '⌫', run: actions.clearSelection, disabled: !hasDoc },
        { label: 'Stroke…', run: () => store.set({ dialog: 'strokeSelection' }), disabled: !hasSelection },
        'separator',
        { label: 'Content-Aware Fill…', run: actions.beginContentAwareFill, disabled: !hasSelection },
        { label: 'Content-Aware Scale', keys: '⌥⇧⌘C', run: actions.beginContentAwareScale, disabled: !hasDoc },
        { label: 'Puppet Warp', run: actions.beginPuppetWarp, disabled: !hasDoc },
        { label: 'Perspective Warp', run: actions.beginPerspectiveWarp, disabled: !hasDoc },
        { label: 'Auto-Align Layers…', run: () => store.set({ dialog: 'autoAlign' }), disabled: (store.doc?.selectedTop.length ?? 0) < 2 },
        { label: 'Auto-Blend Layers…', run: () => store.set({ dialog: 'autoBlend' }), disabled: (store.doc?.selectedTop.length ?? 0) < 2 },
        { label: 'Free Transform', keys: '⌘T', run: actions.beginTransform, disabled: !hasDoc },
        {
          label: 'Transform',
          disabled: !hasDoc,
          items: [
            { label: 'Again', keys: '⇧⌘T', run: () => actions.transformAgain(false), disabled: !actions.canTransformAgain() },
            { label: 'Duplicate and Transform Again', keys: '⌥⇧⌘T', run: () => actions.transformAgain(true), disabled: !actions.canTransformAgain() },
            'separator',
            { label: 'Scale', run: () => actions.transformMode(null) },
            { label: 'Rotate', run: () => actions.transformMode(null) },
            { label: 'Skew', run: () => actions.transformMode('skew') },
            { label: 'Distort', run: () => actions.transformMode('distort') },
            { label: 'Perspective', run: () => actions.transformMode('perspective') },
            { label: 'Warp', run: actions.beginWarp },
            'separator',
            { label: 'Rotate 180°', run: () => actions.transformPreset('180') },
            { label: 'Rotate 90° Clockwise', run: () => actions.transformPreset('cw90') },
            { label: 'Rotate 90° Counter Clockwise', run: () => actions.transformPreset('ccw90') },
            'separator',
            { label: 'Flip Horizontal', run: () => actions.transformPreset('flip_h') },
            { label: 'Flip Vertical', run: () => actions.transformPreset('flip_v') },
          ],
        },
        'separator',
        { label: 'Assign Profile…', run: () => store.set({ dialog: 'assignProfile' }), disabled: !hasDoc },
        { label: 'Convert to Profile…', run: () => store.set({ dialog: 'convertProfile' }), disabled: !hasDoc },
        'separator',
        { label: 'Toolbar…', run: () => store.set({ dialog: 'editToolbar' }) },
      ],
    ],
    [
      'Image',
      [
        {
          label: 'Mode',
          disabled: !hasDoc,
          items: [
            { label: 'Bitmap…', check: bitmap, run: () => !bitmap && store.set({ dialog: 'bitmap' }), disabled: !hasDoc || !gray || depth !== 8 },
            { label: 'Grayscale', check: gray, run: () => (duotone || bitmap ? actions.setColorMode('gray') : !gray && store.set({ dialog: 'grayscale' })), disabled: !hasDoc || indexed },
            { label: 'Duotone…', check: duotone, run: () => store.set({ dialog: 'duotone' }), disabled: !hasDoc || !(gray || duotone) || depth !== 8 },
            { label: 'Indexed Color…', check: indexed, run: () => !indexed && store.set({ dialog: 'indexedColor' }), disabled: !hasDoc || gray || duotone || bitmap || depth !== 8 },
            { label: 'RGB Color', check: !gray && !indexed && !duotone && !bitmap, run: () => (gray || indexed || duotone) && actions.setColorMode('rgb'), disabled: !hasDoc || bitmap },
            'separator',
            { label: '1 Bit/Channel', check: bitmap, run: () => undefined, disabled: !bitmap },
            { label: '8 Bits/Channel', check: depth === 8 && !bitmap, run: () => actions.setBitDepth(8), disabled: bitmap },
            { label: '16 Bits/Channel', check: depth === 16, run: () => actions.setBitDepth(16), disabled: indexed || duotone || bitmap },
            { label: '32 Bits/Channel', run: () => undefined, disabled: true },
            'separator',
            { label: 'Color Table…', run: () => store.set({ dialog: 'colorTable' }), disabled: !indexed },
          ],
        },
        'separator',
        { label: 'Duplicate…', run: () => void actions.duplicateDocument(), disabled: !hasDoc },
        'separator',
        { label: 'Apply Image…', run: () => store.set({ dialog: 'applyImage' }), disabled: !hasDoc },
        { label: 'Calculations…', run: () => store.set({ dialog: 'calculations' }), disabled: !hasDoc || !!store.doc?.quickMask },
        'separator',
        { label: 'Variables…', run: () => store.set({ dialog: 'variables' }), disabled: !hasDoc },
        'separator',
        {
          label: 'Analysis',
          disabled: !hasDoc,
          items: [
            { label: 'Set Measurement Scale…', run: () => store.set({ dialog: 'measureScale' }) },
            { label: 'Record Measurements', keys: '⇧⌘M', run: actions.recordMeasurements },
            'separator',
            { label: 'Ruler Tool', run: () => actions.setTool('ruler') },
            { label: 'Count Tool', run: () => actions.setTool('count') },
          ],
        },
        { label: 'Image Size…', keys: '⌥⌘I', run: () => store.set({ dialog: 'imageSize' }), disabled: !hasDoc },
        { label: 'Canvas Size…', keys: '⌥⌘C', run: () => store.set({ dialog: 'canvasSize' }), disabled: !hasDoc },
        {
          label: 'Image Rotation',
          disabled: !hasDoc,
          items: [
            { label: '180°', run: () => actions.rotateImage('180') },
            { label: '90° Clockwise', run: () => actions.rotateImage('cw90') },
            { label: '90° Counter Clockwise', run: () => actions.rotateImage('ccw90') },
            { label: 'Arbitrary…', run: () => store.set({ dialog: 'rotateArbitrary' }) },
            'separator',
            { label: 'Flip Canvas Horizontal', run: () => actions.rotateImage('flip_h') },
            { label: 'Flip Canvas Vertical', run: () => actions.rotateImage('flip_v') },
          ],
        },
        { label: 'Crop', run: actions.cropToSelection, disabled: !hasSelection },
        { label: 'Trim…', run: () => store.set({ dialog: 'trim' }), disabled: !hasDoc },
        { label: 'Reveal All', run: actions.revealAll, disabled: !hasDoc },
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
            { label: 'Color Lookup…', run: () => store.set({ dialog: 'colorLookup' }) },
            'separator',
            { label: 'Invert', keys: '⌘I', run: () => actions.applyAdjust({ kind: 'invert', params: {} }) },
            { label: 'Posterize…', run: () => store.set({ dialog: 'posterize' }) },
            { label: 'Threshold…', run: () => store.set({ dialog: 'threshold' }) },
            { label: 'Gradient Map…', run: () => store.set({ dialog: 'gradientMap' }) },
            { label: 'Selective Color…', run: () => store.set({ dialog: 'selectiveColor' }) },
            'separator',
            { label: 'Shadows/Highlights…', run: () => store.set({ dialog: 'shadowsHighlights' }) },
            'separator',
            { label: 'Desaturate', keys: '⇧⌘U', run: () => actions.applyAdjust({ kind: 'desaturate', params: {} }) },
            { label: 'Match Color…', run: () => store.set({ dialog: 'matchColor' }) },
            { label: 'HDR Toning…', run: () => store.set({ dialog: 'hdrToning' }) },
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
        { label: 'Duplicate Layer', run: actions.duplicateLayer, disabled: !hasDoc },
        { label: 'Delete Layer', run: () => actions.deleteLayer(), disabled: !hasDoc },
        { label: 'Delete Hidden Layers', run: actions.deleteHiddenLayers, disabled: !store.doc?.layers.some((n) => !n.visible) },
        'separator',
        { label: 'New Group', run: () => actions.groupLayer(true), disabled: !hasDoc },
        { label: 'Group Layers', keys: '⌘G', run: () => actions.groupLayer(), disabled: !hasDoc },
        { label: 'Ungroup Layers', keys: '⇧⌘G', run: actions.ungroupLayer, disabled: store.doc?.activeLayer?.kind !== 'group' },
        { label: store.doc?.activeLayer?.clipped ? 'Release Clipping Mask' : 'Create Clipping Mask', keys: '⌥⌘G', run: actions.toggleClippingMask, disabled: !hasDoc || store.doc?.activeLayer?.kind === 'group' },
        'separator',
        {
          label: 'Layer Style',
          disabled: !hasDoc,
          items: [
            ...STYLE_PAGES.map((p) => ({ label: `${p.label}…`, run: () => actions.openLayerStyle(p.id) })),
            'separator' as const,
            ...styleManagementItems(),
          ],
        },
        {
          label: 'New',
          disabled: !hasDoc,
          items: [
            { label: 'Layer…', keys: '⇧⌘N', run: actions.newLayer },
            { label: 'Layer via Copy', keys: '⌘J', run: () => actions.layerViaCopy(false) },
            { label: 'Layer via Cut', keys: '⇧⌘J', run: () => actions.layerViaCopy(true), disabled: !hasSelection },
            'separator',
            { label: 'Artboard…', run: () => store.set({ dialog: 'newArtboard' }) },
            { label: 'Artboard from Group', run: actions.artboardFromGroup, disabled: store.doc?.activeLayer?.kind !== 'group' || !!store.doc?.activeLayer?.parent_id || !!store.doc?.activeLayer?.artboard },
            { label: 'Artboard from Layers', run: actions.artboardFromLayers, disabled: !store.doc?.selectedTop.length },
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
            'separator',
            { label: 'Reverse', run: actions.reverseLayers, disabled: (store.doc?.selectedTop.length ?? 0) < 2 },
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
            { label: 'Pattern…', run: () => actions.newFillLayer('pattern'), disabled: !hasDoc },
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
        { label: 'Hide Layers', keys: '⌘,', run: actions.hideLayers, disabled: !hasDoc },
        { label: 'Stamp Visible', keys: '⌥⇧⌘E', run: actions.stampVisible, disabled: !hasDoc },
        { label: 'Flatten Image', run: actions.flattenImage, disabled: !hasDoc },
        'separator',
        { label: 'Copy CSS', run: () => void copyCss(), disabled: !hasDoc },
        { label: 'Copy SVG', run: () => void copySvg(), disabled: !hasDoc },
        {
          label: store.doc?.activeLayer?.link && (store.doc?.selectedTop.length ?? 0) <= 1 ? 'Unlink Layers' : 'Link Layers',
          run: actions.linkLayers,
          disabled: !hasDoc || ((store.doc?.selectedTop.length ?? 0) < 2 && !store.doc?.activeLayer?.link),
        },
        { label: 'Select Linked Layers', run: actions.selectLinkedLayers, disabled: !store.doc?.activeLayer?.link },
        {
          label: 'Smart Objects',
          disabled: !hasDoc,
          items: [
            {
              label: 'Convert to Smart Object',
              run: () => actions.convertToSmartObject(),
              disabled: !CONVERTIBLE.has(store.doc?.activeLayer?.kind ?? ''),
            },
            { label: 'New Smart Object via Copy', run: actions.newSmartObjectViaCopy, disabled: store.doc?.activeLayer?.kind !== 'smart' },
            'separator',
            { label: 'Edit Contents', run: () => void actions.editSmartContents(), disabled: store.doc?.activeLayer?.kind !== 'smart' },
            { label: 'Reset Transform', run: actions.resetSmartTransform, disabled: store.doc?.activeLayer?.kind !== 'smart' },
            { label: 'Export Contents…', run: () => void actions.exportSmartContents(), disabled: store.doc?.activeLayer?.kind !== 'smart' },
            { label: 'Replace Contents…', run: () => void actions.replaceSmartContents(), disabled: store.doc?.activeLayer?.kind !== 'smart' },
          ],
        },
        {
          label:
            store.doc?.activeLayer?.kind === 'shape'
              ? 'Rasterize Shape'
              : store.doc?.activeLayer?.kind === 'fill'
                ? 'Rasterize Fill Content'
                : store.doc?.activeLayer?.kind === 'smart'
                  ? 'Rasterize Smart Object'
                  : 'Rasterize Type',
          run: () => actions.rasterizeType(),
          disabled: !['text', 'shape', 'fill', 'smart'].includes(store.doc?.activeLayer?.kind ?? ''),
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
            {
              label: activeMask?.linked === false ? 'Link' : 'Unlink',
              run: () => store.doc && actions.linkMask(store.doc.activeLayerId, 'mask', activeMask?.linked === false),
              disabled: !hasMask,
            },
          ],
        },
        {
          label: 'Vector Mask',
          disabled: !hasDoc,
          items: [
            { label: 'Reveal All', run: () => actions.addVectorMask('reveal_all'), disabled: hasVectorMask },
            { label: 'Hide All', run: () => actions.addVectorMask('hide_all'), disabled: hasVectorMask },
            { label: 'Current Path', run: () => actions.addVectorMask('path'), disabled: hasVectorMask || !hasRealPath },
            'separator',
            { label: 'Delete', run: () => actions.deleteVectorMask(), disabled: !hasVectorMask },
            { label: 'Rasterize', run: () => actions.rasterizeVectorMask(), disabled: !hasVectorMask },
            'separator',
            {
              label: vectorEnabled === false ? 'Enable' : 'Disable',
              run: () => store.doc && actions.enableVectorMask(store.doc.activeLayerId, vectorEnabled === false),
              disabled: !hasVectorMask,
            },
            {
              label: activeVector?.linked === false ? 'Link' : 'Unlink',
              run: () => store.doc && actions.linkMask(store.doc.activeLayerId, 'vector_mask', activeVector?.linked === false),
              disabled: !hasVectorMask,
            },
          ],
        },
        {
          label: 'Matting',
          disabled: !hasDoc,
          items: [
            { label: 'Defringe…', run: () => store.set({ dialog: 'defringe' }) },
            { label: 'Remove Black Matte', run: () => actions.matting('remove_black') },
            { label: 'Remove White Matte', run: () => actions.matting('remove_white') },
          ],
        },
      ],
    ],
    [
      'Type',
      [
        {
          label: 'Panels',
          items: [
            ...(['Character', 'Glyphs', 'Paragraph'] as const).map((name) => ({ label: `${name} Panel`, check: panelShown(s, panelItem(name)), run: () => store.set(togglePanel(s, panelItem(name))) })),
          ],
        },
        {
          label: 'Anti-Alias',
          disabled: !typeLayer,
          items: ANTIALIAS_MODES.map((m) => ({
            label: m.label,
            check: !!typeLayer?.text && antialiasOf(typeLayer.text) === m.id,
            run: () => typeLayer && actions.restyleTextLayer(typeLayer.id, antialiasPatch(m.id), `Anti-Alias ${m.label}`),
          })),
        },
        {
          label: 'Orientation',
          disabled: !typeLayer,
          items: [
            { label: 'Horizontal', check: !typeLayer?.text?.vertical, run: () => typeLayer && actions.restyleTextLayer(typeLayer.id, { vertical: false }, 'Horizontal Orientation') },
            { label: 'Vertical', check: !!typeLayer?.text?.vertical, run: () => typeLayer && actions.restyleTextLayer(typeLayer.id, { vertical: true }, 'Vertical Orientation') },
          ],
        },
        'separator',
        { label: 'Warp Text…', run: () => store.set({ dialog: 'warpText' }), disabled: !typeLayer },
        'separator',
        { label: 'Convert to Shape', run: () => typeLayer && actions.convertTextToShape(typeLayer.id), disabled: !typeLayer },
        { label: 'Create Work Path', run: () => typeLayer && actions.createWorkPathFromText(typeLayer.id), disabled: !typeLayer },
        { label: 'Rasterize Type Layer', run: () => typeLayer && actions.rasterizeType(typeLayer.id), disabled: !typeLayer },
        'separator',
        { label: 'Update All Text Layers', run: actions.updateAllTextLayers, disabled: !hasDoc || !store.doc?.layers.some((n) => n.kind === 'text') },
        { label: 'Paste Lorem Ipsum', run: actions.pasteLoremIpsum, disabled: !s.textEdit },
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
        { label: 'All Layers', keys: '⌥⌘A', run: actions.selectAllLayers, disabled: !hasDoc },
        { label: 'Similar Layers', run: actions.selectSimilarLayers, disabled: !hasDoc },
        { label: 'Find Layers', keys: '⌥⇧⌘F', run: actions.findLayers, disabled: !hasDoc },
        { label: 'Isolate Layers', check: s.layerFilter.on && s.layerFilter.mode === 'selected', run: actions.isolateLayers, disabled: !hasDoc },
        'separator',
        { label: 'Color Range…', run: () => store.set({ dialog: 'colorRange', colorSamples: [] }), disabled: !hasDoc },
        { label: 'Focus Area…', run: () => store.set({ dialog: 'focusArea' }), disabled: !hasDoc },
        { label: 'Subject', run: () => void actions.selectSubject(), disabled: !hasDoc },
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
        { label: 'Select and Mask…', keys: '⌥⌘R', run: () => store.set({ dialog: 'selectAndMask' }), disabled: !hasSelection },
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
        { label: store.state.lastFilter ? actions.filterLabel(store.state.lastFilter.filter.kind) : 'Last Filter', keys: '⌃⌘F', run: actions.applyLastFilter, disabled: !hasDoc || !store.state.lastFilter },
        'separator',
        { label: 'Filter Gallery…', run: () => store.set({ dialog: 'filterGallery' }), disabled: !hasDoc },
        { label: 'Camera Raw Filter…', keys: '⇧⌘A', run: () => store.set({ dialog: 'cameraRaw' }), disabled: !hasDoc },
        { label: 'Lens Correction…', keys: '⇧⌘R', run: () => store.set({ dialog: 'lensCorrection' }), disabled: !hasDoc },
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
            { label: 'Lens Blur…', run: () => store.set({ dialog: 'lensBlur' }), disabled: !hasDoc },
            { label: 'Motion Blur…', run: () => store.set({ dialog: 'motionBlur' }), disabled: !hasDoc },
            { label: 'Radial Blur…', run: () => store.set({ dialog: 'radialBlur' }), disabled: !hasDoc },
            { label: 'Shape Blur…', run: () => store.set({ dialog: 'shapeBlur' }), disabled: !hasDoc },
            { label: 'Smart Blur…', run: () => store.set({ dialog: 'smartBlur' }), disabled: !hasDoc },
            { label: 'Surface Blur…', run: () => store.set({ dialog: 'surfaceBlur' }), disabled: !hasDoc },
          ],
        },
        {
          label: 'Distort',
          disabled: !hasDoc,
          items: [
            { label: 'Displace…', run: () => store.set({ dialog: 'displace' }), disabled: !hasDoc },
            { label: 'Pinch…', run: () => store.set({ dialog: 'pinch' }), disabled: !hasDoc },
            { label: 'Polar Coordinates…', run: () => store.set({ dialog: 'polar' }), disabled: !hasDoc },
            { label: 'Ripple…', run: () => store.set({ dialog: 'ripple' }), disabled: !hasDoc },
            { label: 'Shear…', run: () => store.set({ dialog: 'shear' }), disabled: !hasDoc },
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
            { label: 'Reduce Noise…', run: () => store.set({ dialog: 'reduceNoise' }), disabled: !hasDoc },
          ],
        },
        {
          label: 'Pixelate',
          disabled: !hasDoc,
          items: [
            { label: 'Color Halftone…', run: () => store.set({ dialog: 'colorHalftone' }), disabled: !hasDoc },
            { label: 'Crystallize…', run: () => store.set({ dialog: 'crystallize' }), disabled: !hasDoc },
            { label: 'Facet', run: () => actions.applyFilterNow({ kind: 'facet', radius: 1 }), disabled: !hasDoc },
            { label: 'Fragment', run: () => actions.applyFilterNow({ kind: 'fragment', radius: 1 }), disabled: !hasDoc },
            { label: 'Mezzotint…', run: () => store.set({ dialog: 'mezzotint' }), disabled: !hasDoc },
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
            { label: 'Lighting Effects…', run: () => store.set({ dialog: 'lightingEffects' }), disabled: !hasDoc },
            { label: 'Fibers…', run: () => store.set({ dialog: 'fibers' }), disabled: !hasDoc },
            { label: 'Flame…', run: () => store.set({ dialog: 'flame' }), disabled: !hasDoc },
            { label: 'Picture Frame…', run: () => store.set({ dialog: 'pictureFrame' }), disabled: !hasDoc },
            { label: 'Tree…', run: () => store.set({ dialog: 'tree' }), disabled: !hasDoc },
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
            { label: 'Smart Sharpen…', run: () => store.set({ dialog: 'smartSharpen' }), disabled: !hasDoc },
            { label: 'Unsharp Mask…', run: () => store.set({ dialog: 'unsharpMask' }), disabled: !hasDoc },
          ],
        },
        {
          label: 'Stylize',
          disabled: !hasDoc,
          items: [
            { label: 'Diffuse', run: () => actions.applyFilterNow({ kind: 'diffuse', radius: 1 }), disabled: !hasDoc },
            { label: 'Emboss…', run: () => store.set({ dialog: 'emboss' }), disabled: !hasDoc },
            { label: 'Extrude…', run: () => store.set({ dialog: 'extrude' }), disabled: !hasDoc },
            { label: 'Find Edges', run: () => actions.applyFilter({ kind: 'find_edges', radius: 1 }), disabled: !hasDoc },
            { label: 'Oil Paint…', run: () => store.set({ dialog: 'oilPaint' }), disabled: !hasDoc },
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
            { label: 'De-Interlace…', run: () => store.set({ dialog: 'deInterlace' }), disabled: !hasDoc },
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
      ],
    ],
    [
      'View',
      [
        { label: 'Zoom In', keys: '⌘+', run: () => actions.zoomAt(2), disabled: !hasDoc },
        { label: 'Zoom Out', keys: '⌘−', run: () => actions.zoomAt(0.5), disabled: !hasDoc },
        { label: 'Fit on Screen', keys: '⌘0', run: () => actions.fit(), disabled: !hasDoc },
        { label: '100%', keys: '⌘1', run: actions.actualPixels, disabled: !hasDoc },
        { label: '200%', run: () => actions.zoomTo(200), disabled: !hasDoc },
        'separator',
        { label: 'Flip Horizontal', check: !!store.doc?.view.flip, run: () => actions.flipView(), disabled: !hasDoc },
        'separator',
        {
          label: 'Proof Setup',
          items: [
            {
              label: s.cmykProof.custom ? `Custom: ${s.cmykProof.name}` : 'Working CMYK',
              check: s.proofSetup === 'cmyk',
              run: () => (s.cmykProof.custom ? store.set({ proofSetup: 'cmyk', proofColors: true }) : actions.chooseWorkingCmyk()),
            },
            { label: 'Custom…', run: () => store.set({ dialog: 'proofSetup' }) },
            'separator',
            ...(Object.keys(PROOF_LABELS) as ProofSetup[])
              .filter((id) => id !== 'cmyk')
              .map((id) => ({
                label: PROOF_LABELS[id],
                check: s.proofSetup === id,
                run: () => store.set({ proofSetup: id, proofColors: true }),
              })),
          ],
        },
        { label: 'Proof Colors', keys: '⌘Y', check: s.proofColors, run: () => store.set({ proofColors: !s.proofColors }), disabled: !hasDoc },
        { label: 'Gamut Warning', keys: '⇧⌘Y', check: s.gamutWarning, run: actions.toggleGamutWarning, disabled: !hasDoc },
        'separator',
        {
          label: 'Screen Mode',
          items: [
            { label: 'Standard Screen Mode', check: s.screenMode === 'standard', run: () => store.set({ screenMode: 'standard' }) },
            { label: 'Full Screen Mode With Menu Bar', check: s.screenMode === 'menuBar', run: () => store.set({ screenMode: 'menuBar' }) },
            { label: 'Full Screen Mode', check: s.screenMode === 'full', run: () => store.set({ screenMode: 'full' }) },
          ],
        },
        'separator',
        { label: 'Extras', keys: '⌘H', check: s.extras, run: () => store.set({ extras: !s.extras }) },
        {
          label: 'Show',
          items: [
            ...EXTRA_ITEMS.map((x) => ({ label: x.label, ...(x.keys ? { keys: x.keys } : {}), check: extraShown(s, x.key), run: () => store.set(toggleExtra(s, x.key)) })),
            'separator' as const,
            { label: 'All', run: () => store.set(setAllExtras(true)) },
            { label: 'None', run: () => store.set(setAllExtras(false)) },
          ],
        },
        'separator',
        { label: 'Rulers', keys: '⌘R', check: s.rulers, run: () => store.set({ rulers: !s.rulers }) },
        'separator',
        { label: 'Snap', keys: '⇧⌘;', check: s.snap, run: () => store.set({ snap: !s.snap }) },
        {
          label: 'Snap To',
          items: [
            ...SNAP_ITEMS.map(([key, label]) => ({ label, check: s.snapTo[key], run: () => store.set({ snapTo: { ...s.snapTo, [key]: !s.snapTo[key] } }) })),
            'separator' as const,
            { label: 'All', run: () => store.set({ snapTo: { guides: true, grid: true, layers: true, bounds: true } }) },
            { label: 'None', run: () => store.set({ snapTo: { guides: false, grid: false, layers: false, bounds: false } }) },
          ],
        },
        { label: 'Lock Guides', keys: '⌥⌘;', check: s.lockGuides, run: () => store.set({ lockGuides: !s.lockGuides }) },
        { label: 'Clear Guides', run: () => store.doc && clearGuides(store.doc), disabled: !hasDoc },
        { label: 'New Guide…', run: () => store.set({ dialog: 'newGuide' }), disabled: !hasDoc },
        { label: 'New Guide Layout…', run: () => store.set({ dialog: 'newGuideLayout' }), disabled: !hasDoc },
        { label: 'New Guides From Shape', run: () => store.doc && guidesFromShape(store.doc), disabled: !store.doc?.activeLayer },
        'separator',
        { label: 'Performance HUD', check: s.hud, run: () => store.set({ hud: !s.hud }) },
      ],
    ],
    [
      'Window',
      [
        {
          label: 'Workspace',
          items: [
            ...allWorkspaces().map((w) => ({ label: w.name === ESSENTIALS ? 'Essentials (Default)' : w.name, check: s.workspace === w.name, run: () => applyWorkspace(w.name) })),
            'separator' as const,
            { label: `Reset ${s.workspace}`, run: () => applyWorkspace(s.workspace) },
            { label: 'New Workspace…', run: () => store.set({ dialog: 'newWorkspace' }) },
            { label: 'Delete Workspace…', run: () => store.set({ dialog: 'deleteWorkspace' }), disabled: userWorkspaces().length === 0 },
            'separator' as const,
            { label: 'Keyboard Shortcuts & Menus…', run: () => store.set({ dialog: 'keyboardShortcuts' }) },
          ],
        },
        {
          label: 'Arrange',
          disabled: s.docs.length < 2,
          items: [
            { label: 'Consolidate All to Tabs', check: true, run: () => undefined },
            'separator' as const,
            { label: 'Match Zoom', run: () => actions.matchViews({ zoom: true }) },
            { label: 'Match Location', run: () => actions.matchViews({ location: true }) },
            { label: 'Match Rotation', run: () => actions.matchViews({ rotation: true }) },
            { label: 'Match All', run: () => actions.matchViews({ zoom: true, location: true, rotation: true }) },
          ],
        },
        'separator',
        ...PANEL_ITEMS.map((p) => ({ label: p.label, ...(p.keys ? { keys: p.keys } : {}), check: panelShown(s, p), run: () => store.set(togglePanel(s, p)) })),
      ],
    ],
    [
      PANEL_MENUS,
      [
        {
          label: 'Channels',
          items: [
            { label: gray ? 'Gray' : 'RGB', keys: '⌘2', run: () => store.doc?.setChannelTarget(null), disabled: !hasDoc },
            ...(['red', 'green', 'blue'] as const).map((c, i) => ({
              label: c[0]!.toUpperCase() + c.slice(1),
              keys: `⌘${i + 3}`,
              run: () => store.doc?.setChannelTarget(c),
              disabled: !hasDoc || gray,
            })),
            ...[0, 1, 2, 3].map((i) => ({
              label: `Alpha Channel ${i + 1}`,
              keys: `⌘${i + 6}`,
              run: () => {
                const ch = store.doc?.channels.filter((c) => !c.quick_mask)[i]
                if (ch) store.doc?.setChannelTarget(ch.id)
              },
              disabled: !store.doc?.channels.filter((c) => !c.quick_mask)[i],
            })),
          ],
        },
      ],
    ],
    ['Help', [{ label: 'About Dopame Prism', run: () => store.set({ dialog: 'about' }) }, 'separator', { label: 'Benchmark: Reload Layers ×10', run: () => void actions.benchmarkReload(10), disabled: !hasDoc }]],
  ]
}
