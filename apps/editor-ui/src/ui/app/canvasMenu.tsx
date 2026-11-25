import * as actions from '../../actions/index.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { PopupMenu, type MenuEntry } from '../widgets/layerMenus.tsx'

const SELECT_TOOLS = new Set(['marquee', 'ellipse', 'rowMarquee', 'columnMarquee', 'lasso', 'polygon', 'magneticLasso', 'quickSelection', 'wand'])

export function CanvasMenu() {
  const menu = useApp((s) => s.canvasMenu)
  const tool = useApp((s) => s.tool)
  const doc = useDoc()
  if (!menu || !doc) return null
  const close = () => store.set({ canvasMenu: null })
  const open = (dialog: Parameters<typeof store.set>[0]) => () => store.set(dialog)
  let items: MenuEntry[]
  if (menu.layers) {
    items = menu.layers.length
      ? menu.layers.map((id) => ({ label: doc.layers.find((n) => n.id === id)?.name ?? id, run: () => doc.setActive(id) }))
      : [{ label: 'No layer under the pointer', disabled: true }]
  } else if (doc.selection) {
    items = [
      { label: 'Deselect', run: actions.deselect },
      { label: 'Select Inverse', run: actions.invertSelection },
      { label: 'Feather…', run: open({ dialog: 'feather' }) },
      { label: 'Select and Mask…', run: open({ dialog: 'selectAndMask' }) },
      'separator',
      { label: 'Save Selection…', run: open({ dialog: 'saveSelection' }) },
      { label: 'Make Work Path…', run: () => actions.pathFromSelection() },
      'separator',
      { label: 'Layer via Copy', run: () => actions.layerViaCopy(false) },
      { label: 'Layer via Cut', run: () => actions.layerViaCopy(true) },
      { label: 'New Layer…', run: actions.newLayer },
      'separator',
      { label: 'Free Transform', run: actions.beginTransform },
      { label: 'Transform Selection', run: actions.beginTransformSelection },
      'separator',
      { label: 'Fill…', run: open({ dialog: 'fill' }) },
      { label: 'Stroke…', run: open({ dialog: 'strokeSelection' }) },
    ]
  } else {
    items = [
      ...(SELECT_TOOLS.has(tool)
        ? [{ label: 'Select All', run: actions.selectAll }, { label: 'Reselect', run: actions.reselect, disabled: !doc.canReselect }, 'separator' as const]
        : []),
      { label: 'New Layer…', run: actions.newLayer },
      { label: 'Duplicate Layer', run: actions.duplicateLayer },
      { label: 'Free Transform', run: actions.beginTransform },
      'separator',
      { label: 'Undo', run: actions.undo },
      { label: 'Redo', run: actions.redo },
      'separator',
      { label: 'Fill…', run: open({ dialog: 'fill' }) },
    ]
  }
  return <PopupMenu items={items} x={menu.x} y={menu.y} close={close} />
}
