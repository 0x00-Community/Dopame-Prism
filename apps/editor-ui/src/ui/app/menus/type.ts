import { ANTIALIAS_MODES, antialiasOf, antialiasPatch } from '../../../paint/text.ts'
import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { panelItem, panelShown, togglePanel } from '../panelCommands.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function typeMenu({ hasDoc, s, typeLayer }: MenuContext): MenuEntry[] {
  return [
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
  ]
}
