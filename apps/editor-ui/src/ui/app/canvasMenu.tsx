import * as actions from '../../actions/index.ts'
import { placeGuide, selectGuide } from '../../actions/index.ts'
import { PASTEBOARDS, pasteboardOf, type Preferences } from '../../platform/prefs.ts'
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

function fromMenu(id: string, patch: Partial<PopupItem> = {}): PopupItem {
  const item = menuCommand(id)
  return {
    label: item?.label ?? id,
    ...(item?.run ? { run: item.run } : {}),
    disabled: !item || !!item.disabled,
    ...(item?.check !== undefined ? { check: item.check } : {}),
    ...patch,
  }
}

function setPrefs(patch: Partial<Preferences>): void {
  actions.setPreferences(patch)
}

function transformRows(s: AppState): MenuEntry[] {
  const mode = s.transform?.mode
  return [
    fromMenu('edit.transform.scale'),
    fromMenu('edit.transform.rotate'),
    fromMenu('edit.transform.skew', { check: mode === 'skew' }),
    fromMenu('edit.transform.distort', { check: mode === 'distort' }),
    fromMenu('edit.transform.perspective', { check: mode === 'perspective' }),
    fromMenu('edit.transform.warp'),
    'separator',
    fromMenu('edit.transform.rotate180'),
    fromMenu('edit.transform.rotate90Clockwise'),
    fromMenu('edit.transform.rotate90CounterClockwise'),
    'separator',
    fromMenu('edit.transform.flipHorizontal'),
    fromMenu('edit.transform.flipVertical'),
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
    fromMenu('type.pasteLoremIpsum'),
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
    fromMenu('view.lockGuides'),
    fromMenu('view.clearGuides'),
    fromMenu('view.newGuide'),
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
    fromMenu('view.fitOnScreen'),
    { label: 'Fill Screen', run: () => actions.fillScreen() },
    fromMenu('view.100Percent'),
    fromMenu('view.200Percent'),
    'separator',
    fromMenu('view.zoomIn', { run: () => actions.zoomAt(2, cssX, cssY) }),
    fromMenu('view.zoomOut', { run: () => actions.zoomAt(0.5, cssX, cssY) }),
  ]
}

function selectionRows(): MenuEntry[] {
  return [
    fromMenu('select.deselect'),
    fromMenu('select.inverse', { label: 'Select Inverse' }),
    fromMenu('select.modify.feather', { label: 'Feather…' }),
    fromMenu('select.selectAndMask'),
    'separator',
    fromMenu('select.saveSelection'),
    { label: 'Make Work Path…', run: () => actions.pathFromSelection() },
    'separator',
    fromMenu('layer.new.layerViaCopy'),
    fromMenu('layer.new.layerViaCut'),
    fromMenu('layer.newLayer', { label: 'New Layer…' }),
    'separator',
    fromMenu('edit.freeTransform'),
    fromMenu('select.transformSelection'),
    'separator',
    fromMenu('edit.fill'),
    fromMenu('edit.stroke'),
  ]
}

function defaultRows(tool: ToolId): MenuEntry[] {
  return [
    ...(SELECT_TOOLS.has(tool) ? [fromMenu('select.all', { label: 'Select All' }), fromMenu('select.reselect'), 'separator' as const] : []),
    fromMenu('layer.newLayer', { label: 'New Layer…' }),
    fromMenu('layer.duplicateLayer'),
    fromMenu('edit.freeTransform'),
    'separator',
    fromMenu('edit.undo'),
    fromMenu('edit.redo'),
    'separator',
    fromMenu('edit.fill'),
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
    fromMenu('file.closeAll'),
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
