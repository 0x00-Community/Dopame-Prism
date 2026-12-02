import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function panelsMenu({ hasDoc, gray }: MenuContext): MenuEntry[] {
  return [
    {
      label: 'Channels',
      items: [
        { id: 'panels.channels.composite', label: gray ? 'Gray' : 'RGB', keys: '⌘2', run: () => store.doc?.setChannelTarget(null), disabled: !hasDoc },
        ...(['red', 'green', 'blue'] as const).map((c, i) => ({
          id: `panels.channels.${c}`,
          label: c[0]!.toUpperCase() + c.slice(1),
          keys: `⌘${i + 3}`,
          run: () => store.doc?.setChannelTarget(c),
          disabled: !hasDoc || gray,
        })),
        ...[0, 1, 2, 3].map((i) => ({
          id: `panels.channels.alphaChannel${i + 1}`,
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
  ]
}
