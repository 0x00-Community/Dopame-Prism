export interface Extent {
  readonly left: number
  readonly right: number
}

export function overflowCut(children: readonly Extent[], clientWidth: number, scrollWidth: number, moreWidth: number): number | null {
  if (scrollWidth <= clientWidth + 1) return null
  const limit = clientWidth - moreWidth
  const at = children.findIndex((c) => c.right > limit)
  return at < 0 ? null : at
}
