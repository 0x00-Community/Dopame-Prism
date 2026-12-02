import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import type { MenuContext, MenuEntry } from './types.ts'

export function helpMenu({ hasDoc }: MenuContext): MenuEntry[] {
  return [
    { label: 'About Dopame Prism', run: () => store.set({ dialog: 'about' }) },
    'separator',
    { label: 'Benchmark: Reload Layers ×10', run: () => void actions.benchmarkReload(10), disabled: !hasDoc },
  ]
}
