import type { LayerDisplayMeta } from '../../model/display.ts'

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
    o.solo !== m.solo ||
    JSON.stringify(o.adjust) !== JSON.stringify(m.adjust) ||
    JSON.stringify(o.overlay) !== JSON.stringify(m.overlay) ||
    o.gradient?.table !== m.gradient?.table
  )
}

export function firstChange(before: readonly LayerDisplayMeta[], after: readonly LayerDisplayMeta[]): number {
  const n = Math.min(before.length, after.length)
  for (let i = 0; i < n; i++) if (metaChanged(before[i]!, after[i]!)) return i
  return before.length === after.length ? -1 : n
}
