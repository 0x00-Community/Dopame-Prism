import { pathOf, pathOwner } from '../../../model/paths.ts'
import { bitDepth } from '../../../model/colorProfile.ts'
import { store } from '../../../state/store.ts'

interface MenuItemBase {
  readonly label: string
  readonly keys?: string
  readonly disabled?: boolean
  readonly check?: boolean
  readonly items?: readonly MenuEntry[]
}

export type MenuItem = MenuItemBase & ({ readonly id: string; readonly run: () => void } | { readonly id?: undefined; readonly run?: undefined })

export type MenuEntry = MenuItem | 'separator'

export function menuContext() {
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
  const hasRealPath = !!store.doc?.snapshot.paths?.some((p) => p.id === s.activePath && !pathOwner(p))
  const activePathShape = !!store.doc && !!pathOf(store.doc.snapshot.paths, s.activePath, store.doc.activeLayerId)
  const gray = store.doc?.snapshot.color_mode === 'gray'
  const indexed = store.doc?.snapshot.color_mode === 'indexed'
  const duotone = store.doc?.snapshot.color_mode === 'duotone'
  const bitmap = store.doc?.snapshot.color_mode === 'bitmap'
  const typeLayer = store.doc?.activeLayer?.kind === 'text' ? store.doc.activeLayer : undefined
  return {
    hasDoc,
    depth,
    hasSelection,
    activeMask,
    hasMask,
    maskEnabled,
    activeVector,
    hasVectorMask,
    vectorEnabled,
    s,
    hasRealPath,
    activePathShape,
    gray,
    indexed,
    duotone,
    bitmap,
    typeLayer,
  }
}

export type MenuContext = ReturnType<typeof menuContext>
