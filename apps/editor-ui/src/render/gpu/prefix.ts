import type { LayerDisplayMeta } from '../../model/display.ts'
import type { Rect } from '../../model/types.ts'

export const META_STRIDE = 240

export interface Metas {
  readonly words: Uint32Array
  readonly active: number
}

export interface Span {
  readonly metas?: Metas
  readonly start?: number
  readonly end?: number
  readonly prefix?: boolean
  readonly prefixAt?: Rect
}

export const sameRect = (a: Rect, b: Rect): boolean => a.x === b.x && a.y === b.y && a.w === b.w && a.h === b.h

export function metaChanged(o: LayerDisplayMeta, m: LayerDisplayMeta): boolean {
  return (
    o.id !== m.id ||
    o.visible !== m.visible ||
    o.opacity !== m.opacity ||
    o.fill !== m.fill ||
    o.blendIf?.join() !== m.blendIf?.join() ||
    o.mode !== m.mode ||
    o.mask !== m.mask ||
    o.op !== m.op ||
    o.isolated !== m.isolated ||
    o.atop !== m.atop ||
    o.keepAlpha !== m.keepAlpha ||
    o.uncomposite !== m.uncomposite ||
    o.knockout !== m.knockout ||
    o.mark !== m.mark ||
    o.shadow !== m.shadow ||
    o.maskValue !== m.maskValue ||
    o.solo !== m.solo ||
    JSON.stringify(o.adjust) !== JSON.stringify(m.adjust) ||
    JSON.stringify(o.overlay) !== JSON.stringify(m.overlay) ||
    o.gradient?.table !== m.gradient?.table ||
    JSON.stringify(o.board) !== JSON.stringify(m.board)
  )
}

export function firstChange(before: readonly LayerDisplayMeta[], after: readonly LayerDisplayMeta[]): number {
  const n = Math.min(before.length, after.length)
  for (let i = 0; i < n; i++) if (metaChanged(before[i]!, after[i]!)) return i
  return before.length === after.length ? -1 : n
}

export const MIN_CUT = 2

export interface CompositeStat {
  readonly mode: 'off' | 'none' | 'below' | 'budget' | 'build' | 'hit'
  readonly metas: number
  readonly cut: number
  readonly px: number
  readonly prefixPx: number
  readonly upperPx: number
}

export function ownerOf(id: string): string {
  if (id.startsWith('::')) return id
  const at = id.search(/::|#|@/)
  return at < 0 ? id : id.slice(0, at)
}

export function prefixCut(order: readonly Pick<LayerDisplayMeta, 'id' | 'op'>[], activeId: string | null): number {
  if (!activeId) return 0
  const owner = ownerOf(activeId)
  const first = order.findIndex((m) => ownerOf(m.id) === owner)
  if (first < 0) return 0
  let depth = 0
  let cut = 0
  for (let i = 0; i <= first; i++) {
    if (depth === 0) cut = i
    const op = order[i]!.op
    // A knockout mark lives in the pass's registers, not in the prefix texture, so the prefix ends before it.
    if (op === 'mark') break
    if (op === 'begin') depth++
    else if (op === 'end') depth = Math.max(0, depth - 1)
  }
  return cut
}
