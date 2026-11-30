import * as actions from '../../actions/index.ts'
import { placeGuide, selectGuide } from '../../actions/guides.ts'
import { PASTEBOARDS, pasteboardOf, savePrefs, type Preferences } from '../../platform/prefs.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, useApp, useDoc, type AppState, type CanvasMenuTarget, type ToolId } from '../../state/store.ts'
import { BrushPickerPopover } from '../options/brushPicker.tsx'
import { isBrushTool } from '../viewport/gestures/paint.ts'
import { openColorPicker } from '../widgets/pickerRequest.ts'
import { PopupMenu, type MenuEntry, type PopupItem } from '../widgets/popupMenu.tsx'
import { menuCommand } from './menus.ts'

export type CanvasMenuModel = readonly MenuEntry[] | 'brushPicker'

const SELECT_TOOLS = new Set<ToolId>(['marquee', 'ellipse', 'rowMarquee', 'columnMarquee', 'lasso', 'polygon', 'magneticLasso', 'objectSelection', 'quickSelection', 'wand'])
const TONING_TOOLS = new Set<ToolId>(['backgroundEraser', 'dodge', 'burn', 'sponge', 'blur', 'sharpen', 'smudge', 'mixer'])
const VIEW_TOOLS = new Set<ToolId>(['hand', 'zoom', 'rotateView'])

function fromMenu(path: string, patch: Partial<PopupItem> = {}): PopupItem {
  const item = menuCommand(path)
  const label = path.slice(path.lastIndexOf('>') + 1)
  return { label: item?.label ?? label, ...(item?.run ? { run: item.run } : {}), disabled: !item || !!item.disabled, ...(item?.check !== undefined ? { check: item.check } : {}), ...patch }
}

function setPrefs(patch: Partial<Preferences>): void {
  const next = { ...store.state.prefs, ...patch }
  store.set({ prefs: next })
  savePrefs(next)
  actions.viewport.invalidate()
}

function transformRows(s: AppState): MenuEntry[] {
  const mode = s.transform?.mode
  return [
    fromMenu('Edit>Transform>Scale'),
    fromMenu('Edit>Transform>Rotate'),
    fromMenu('Edit>Transform>Skew', { check: mode === 'skew' }),
    fromMenu('Edit>Transform>Distort', { check: mode === 'distort' }),
    fromMenu('Edit>Transform>Perspective', { check: mode === 'perspective' }),
    fromMenu('Edit>Transform>Warp'),
    'separator',
    fromMenu('Edit>Transform>Rotate 180°'),
    fromMenu('Edit>Transform>Rotate 90° Clockwise'),
    fromMenu('Edit>Transform>Rotate 90° Counter Clockwise'),
    'separator',
    fromMenu('Edit>Transform>Flip Horizontal'),
    fromMenu('Edit>Transform>Flip Vertical'),
    'separator',
    { label: 'Commit Transform', run: actions.commitTransform },
    { label: 'Cancel Transform', run: actions.cancelTransform },
  ]
}

function pendingCrop(s: AppState, doc: DocumentSession): boolean {
  const c = s.crop
  return s.tool === 'crop' && !!c && (c.x !== 0 || c.y !== 0 || c.w !== doc.snapshot.width || c.h !== doc.snapshot.height)
}

function modalRows(s: AppState, doc: DocumentSession): MenuEntry[] | null {
  if (s.transform) return transformRows(s)
  if (s.warp) return [{ label: 'Warp', check: true }, 'separator', { label: 'Commit Warp', run: actions.commitWarp }, { label: 'Cancel Warp', run: actions.cancelWarp }]
  if (pendingCrop(s, doc)) return [{ label: 'Crop', run: actions.commitCrop }, { label: 'Cancel', run: actions.cancelCrop }]
  if (s.tool === 'perspectiveCrop' && s.perspCrop) return [{ label: 'Crop', run: actions.commitPerspectiveCrop }, { label: 'Cancel', run: () => actions.setPerspectiveCrop(null) }]
  return null
}

function textRows(): MenuEntry[] {
  return [
    fromMenu('Type>Paste Lorem Ipsum'),
    'separator',
    { label: 'Commit Text', run: actions.commitText },
    { label: 'Cancel Text Editing', run: actions.cancelText },
  ]
}

function guideRows(doc: DocumentSession, guide: { readonly axis: 'h' | 'v'; readonly index: number }): MenuEntry[] {
  return [
    {
      label: 'Edit Guide…',
      run: () => {
        selectGuide(doc, guide)
        store.set({ dialog: 'editGuide' })
      },
    },
    { label: 'Delete Guide', run: () => placeGuide(doc, guide, null), disabled: store.state.lockGuides },
    'separator',
    fromMenu('View>Lock Guides'),
    fromMenu('View>Clear Guides'),
    fromMenu('View>New Guide…'),
  ]
}

function layerRows(doc: DocumentSession, layers: readonly string[]): MenuEntry[] {
  if (!layers.length) return [{ label: 'No layer under the pointer', disabled: true }]
  return layers.map((id) => ({ label: doc.layers.find((n) => n.id === id)?.name ?? id, check: id === doc.activeLayerId, run: () => doc.setActive(id) }))
}

function pasteboardRows(s: AppState): MenuEntry[] {
  const p = s.prefs
  return [
    ...PASTEBOARDS.map(([id, label]) => ({ label, check: p.pasteboard === id, run: () => setPrefs({ pasteboard: id }) })),
    'separator',
    {
      label: 'Custom…',
      check: p.pasteboard === 'custom',
      run: () => openColorPicker('Custom Pasteboard Color', [...pasteboardOf(p)], (c) => setPrefs({ pasteboard: 'custom', pasteboardCustom: [c[0], c[1], c[2]] })),
    },
  ]
}

function viewRows(cssX: number, cssY: number): MenuEntry[] {
  return [
    fromMenu('View>Fit on Screen'),
    { label: 'Fill Screen', run: () => actions.fillScreen() },
    fromMenu('View>100%'),
    fromMenu('View>200%'),
    'separator',
    fromMenu('View>Zoom In', { run: () => actions.zoomAt(2, cssX, cssY) }),
    fromMenu('View>Zoom Out', { run: () => actions.zoomAt(0.5, cssX, cssY) }),
  ]
}

function selectionRows(): MenuEntry[] {
  return [
    fromMenu('Select>Deselect'),
    fromMenu('Select>Inverse', { label: 'Select Inverse' }),
    fromMenu('Select>Modify>Feather…', { label: 'Feather…' }),
    fromMenu('Select>Select and Mask…'),
    'separator',
    fromMenu('Select>Save Selection…'),
    { label: 'Make Work Path…', run: () => actions.pathFromSelection() },
    'separator',
    fromMenu('Layer>New>Layer via Copy'),
    fromMenu('Layer>New>Layer via Cut'),
    fromMenu('Layer>New Layer', { label: 'New Layer…' }),
    'separator',
    fromMenu('Edit>Free Transform'),
    fromMenu('Select>Transform Selection'),
    'separator',
    fromMenu('Edit>Fill…'),
    fromMenu('Edit>Stroke…'),
  ]
}

function defaultRows(tool: ToolId): MenuEntry[] {
  return [
    ...(SELECT_TOOLS.has(tool) ? [fromMenu('Select>All', { label: 'Select All' }), fromMenu('Select>Reselect'), 'separator' as const] : []),
    fromMenu('Layer>New Layer', { label: 'New Layer…' }),
    fromMenu('Layer>Duplicate Layer'),
    fromMenu('Edit>Free Transform'),
    'separator',
    fromMenu('Edit>Undo'),
    fromMenu('Edit>Redo'),
    'separator',
    fromMenu('Edit>Fill…'),
  ]
}

export function canvasMenuFor(target: CanvasMenuTarget, tool: ToolId, s: AppState, doc: DocumentSession): CanvasMenuModel {
  const modal = modalRows(s, doc)
  if (modal) return modal
  if (s.textEdit) return textRows()
  if (target.guide) return guideRows(doc, target.guide)
  if (target.layers) return layerRows(doc, target.layers)
  if (!target.inside) return pasteboardRows(s)
  if (VIEW_TOOLS.has(tool)) return viewRows(target.cssX, target.cssY)
  if (isBrushTool(tool) || TONING_TOOLS.has(tool)) return 'brushPicker'
  if (doc.selection) return selectionRows()
  return defaultRows(tool)
}

export function docTabMenuFor(id: string, docs: readonly { readonly id: string }[]): MenuEntry[] {
  return [
    { label: 'Close', run: () => void actions.closeDocument(id) },
    { label: 'Close Others', run: () => void actions.closeOthers(id), disabled: docs.length < 2 },
    fromMenu('File>Close All'),
  ]
}

export function CanvasMenu() {
  const state = useApp((s) => (s.canvasMenu ? s : null))
  const doc = useDoc()
  const menu = state?.canvasMenu
  if (!state || !menu || !doc) return null
  const close = () => store.set({ canvasMenu: null })
  const model = canvasMenuFor(menu.target, state.tool, state, doc)
  if (model === 'brushPicker') {
    const brush = state.tool === 'eraser' || state.tool === 'backgroundEraser' ? state.eraser : state.brush
    return <BrushPickerPopover brush={brush} anchor={{ x: menu.x, y: menu.y }} onClose={close} />
  }
  return <PopupMenu items={model} x={menu.x} y={menu.y} close={close} />
}
