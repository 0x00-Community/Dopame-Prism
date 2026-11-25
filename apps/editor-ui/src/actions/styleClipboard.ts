import { store } from '../state/store.ts'
import { op, type EditOp } from '../model/ops.ts'
import { hasEffects } from '../model/styles.ts'
import { ownsPixels } from '../model/layerTree.ts'
import type { LayerStyleSpec } from '../model/types.ts'
import { guarded, viewport } from './internal.ts'

let clipboard: { readonly style: LayerStyleSpec | null; readonly fill: number } | null = null

export function styleClipboardFull(): boolean {
  return clipboard !== null
}

function styleTargets(): string[] {
  const doc = store.doc
  if (!doc) return []
  return doc.selectedTop.filter((id) => {
    const n = doc.layers.find((l) => l.id === id)
    return !!n && ownsPixels(n)
  })
}

function styleOps(ids: readonly string[], style: LayerStyleSpec | null): { ops: EditOp[]; bin?: Uint8Array } {
  const po = style?.pattern_overlay
  const pattern = po?.enabled ? store.state.patterns.find((p) => p.id === po.pattern_id) : undefined
  const spec = style && pattern && po ? { ...style, pattern_overlay: { ...po, w: pattern.w, h: pattern.h, binary_index: 0 } } : style
  return { ops: ids.map((id) => op('layer.style.set', id, { style: spec && hasEffects(spec) ? spec : null })), ...(pattern ? { bin: pattern.rgba } : {}) }
}

export function setEffectsVisible(id: string, visible: boolean): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit(visible ? 'Show Effects' : 'Hide Effects', [op('layer.effects.visible', id, { visible })])).finally(() => viewport.invalidate())
}

export function anyEffectsShown(): boolean {
  return !!store.doc?.layers.some((n) => hasEffects(n.style) && !n.effects_hidden)
}

export function setAllEffectsVisible(visible: boolean): void {
  const doc = store.doc
  if (!doc) return
  const ids = doc.layers.filter((n) => hasEffects(n.style) && !!n.effects_hidden === visible).map((n) => n.id)
  if (!ids.length) return
  void guarded(() => doc.commit(visible ? 'Show All Effects' : 'Hide All Effects', ids.map((id) => op('layer.effects.visible', id, { visible })))).finally(() => viewport.invalidate())
}

export function createEffectLayers(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer || !hasEffects(layer.style) || layer.effects_hidden) return
  void guarded(() => doc.commit('Create Layers', [op('layer.effects.create_layers', layer.id, {})])).finally(() => viewport.invalidate())
}

export function setGlobalLight(angle: number, altitude: number): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit('Global Light', [op('document.global_light.set', '', { angle, altitude })])).finally(() => viewport.invalidate())
}

export function copyLayerStyle(): void {
  const layer = store.doc?.activeLayer
  if (!layer) return
  clipboard = { style: layer.style ?? null, fill: layer.fill ?? 1 }
  store.set({ status: `Copied the layer style of “${layer.name}”` })
}

export function pasteLayerStyle(): void {
  const doc = store.doc
  const ids = styleTargets()
  if (!doc || !clipboard || !ids.length) return
  const { ops, bin } = styleOps(ids, clipboard.style)
  const fill = clipboard.fill
  void guarded(() => doc.commit('Paste Layer Style', [...ops, ...ids.map((id) => op('layer.fill.set', id, { fill }))], bin ? { bin } : {})).finally(() => viewport.invalidate())
}

export function clearLayerStyle(): void {
  const doc = store.doc
  const ids = styleTargets().filter((id) => doc?.layers.find((n) => n.id === id)?.style)
  if (!doc || !ids.length) return
  void guarded(() => doc.commit('Clear Layer Style', styleOps(ids, null).ops)).finally(() => viewport.invalidate())
}

const cap = (v: number, hi: number) => Math.max(0, Math.min(hi, Math.round(v)))

export function scaledStyle(s: LayerStyleSpec, k: number): LayerStyleSpec {
  return {
    ...s,
    drop_shadow: { ...s.drop_shadow, distance: cap(s.drop_shadow.distance * k, 30000), size: cap(s.drop_shadow.size * k, 250) },
    stroke: { ...s.stroke, size: Math.max(1, cap(s.stroke.size * k, 250)) },
    outer_glow: { ...s.outer_glow, size: cap(s.outer_glow.size * k, 250) },
    inner_shadow: { ...s.inner_shadow, distance: cap(s.inner_shadow.distance * k, 30000), size: cap(s.inner_shadow.size * k, 250) },
    inner_glow: { ...s.inner_glow, size: cap(s.inner_glow.size * k, 250) },
    satin: { ...s.satin, distance: Math.max(1, cap(s.satin.distance * k, 250)), size: cap(s.satin.size * k, 250) },
    bevel_emboss: { ...s.bevel_emboss, size: cap(s.bevel_emboss.size * k, 250), soften: cap(s.bevel_emboss.soften * k, 16) },
    pattern_overlay: { ...s.pattern_overlay, scale: Math.max(1, cap(s.pattern_overlay.scale * k, 1000)) },
    gradient_overlay: { ...s.gradient_overlay, scale: Math.max(10, cap(s.gradient_overlay.scale * k, 150)) },
  }
}

export function scaleEffects(percent: number): void {
  const doc = store.doc
  const ids = styleTargets().filter((id) => doc?.layers.find((n) => n.id === id)?.style)
  if (!doc || !ids.length || percent === 100) return
  const ops: EditOp[] = []
  let bin: Uint8Array | undefined
  for (const id of ids) {
    const style = doc.layers.find((n) => n.id === id)!.style!
    const built = styleOps([id], scaledStyle(style, percent / 100))
    ops.push(...built.ops)
    bin = bin ?? built.bin
  }
  void guarded(() => doc.commit('Scale Effects', ops, bin ? { bin } : {})).finally(() => viewport.invalidate())
}
