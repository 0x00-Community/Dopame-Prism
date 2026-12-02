import type { Pattern } from '../../model/patterns.ts'
import type { LayerStyleSpec } from '../../model/types.ts'
import { store } from '../../state/store.ts'

export interface StyleWire {
  readonly spec: LayerStyleSpec
  readonly bin?: Uint8Array
}

function container(parts: readonly Uint8Array[]): Uint8Array {
  const out = new Uint8Array(4 + parts.reduce((n, p) => n + 4 + p.length, 0))
  const view = new DataView(out.buffer)
  view.setUint32(0, parts.length, true)
  let at = 4
  for (const p of parts) {
    view.setUint32(at, p.length, true)
    out.set(p, at + 4)
    at += 4 + p.length
  }
  return out
}

export function stylePixels(style: LayerStyleSpec, effects = true): StyleWire {
  const find = (id: string): Pattern | undefined => store.state.patterns.find((p) => p.id === id)
  const po = style.pattern_overlay
  const overlay = effects && po.enabled ? find(po.pattern_id) : undefined
  const sp = style.stroke.pattern
  const stroke = effects && style.stroke.enabled && style.stroke.fill_type === 'pattern' && sp ? find(sp.pattern_id) : undefined
  const tx = style.bevel_emboss.texture
  const texture = effects && style.bevel_emboss.enabled && tx?.enabled ? find(tx.pattern_id) : undefined
  const parts = [overlay, stroke, texture].filter((p): p is Pattern => !!p)
  if (parts.length === 0) return { spec: style }
  const slot = (p: Pattern | undefined) => parts.indexOf(p!)
  const spec: LayerStyleSpec = {
    ...style,
    ...(overlay ? { pattern_overlay: { ...po, w: overlay.w, h: overlay.h, binary_index: slot(overlay) } } : {}),
    ...(stroke && sp ? { stroke: { ...style.stroke, pattern: { ...sp, w: stroke.w, h: stroke.h, binary_index: slot(stroke) } } } : {}),
    ...(texture && tx ? { bevel_emboss: { ...style.bevel_emboss, texture: { ...tx, w: texture.w, h: texture.h, binary_index: slot(texture) } } } : {}),
  }
  return { spec, bin: parts.length === 1 ? parts[0]!.rgba : container(parts.map((p) => p.rgba)) }
}
