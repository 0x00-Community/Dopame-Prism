import { appliedSettings, saveUserPresets, type BrushPreset } from '../../state/presets/brushPresets.ts'
import { coverageFrom, saveBrushTips, type BrushTip } from '../../state/presets/brushTips.ts'
import { intersect } from '../../model/rect.ts'
import { store, type BrushSettings } from '../../state/store.ts'
import { viewport } from '../../platform/viewport.ts'
import { parseAbr } from '../../formats/abr.ts'
import { pickFile } from '../../platform/fileAccess.ts'
import { notify } from '../../state/notify.ts'

export function brushKey(): 'brush' | 'eraser' {
  return store.state.tool === 'eraser' || store.state.tool === 'backgroundEraser' ? 'eraser' : 'brush'
}

export function adjustBrush(patch: Partial<BrushSettings>): void {
  const key = brushKey()
  store.set((s) => {
    const current = s[key]
    const next = { ...current, ...patch }
    next.size = Math.round(Math.min(2500, Math.max(1, next.size)))
    next.hardness = Math.min(1, Math.max(0, next.hardness))
    next.opacity = Math.min(1, Math.max(0.01, next.opacity))
    next.flow = Math.min(1, Math.max(0.01, next.flow))
    next.angle = Math.min(180, Math.max(-180, next.angle))
    next.roundness = Math.min(1, Math.max(0.01, next.roundness))
    next.spacing = Math.min(10, Math.max(0.01, next.spacing))
    next.scatter = Math.min(10, Math.max(0, next.scatter))
    next.count = Math.round(Math.min(16, Math.max(1, next.count)))
    next.countJitter = Math.min(1, Math.max(0, next.countJitter))
    for (const k of ['sizeJitter', 'minDiameter', 'angleJitter', 'roundnessJitter', 'flowJitter', 'minFlow', 'opacityJitter', 'minOpacity', 'fgBgJitter', 'hueJitter', 'saturationJitter', 'brightnessJitter'] as const) next[k] = Math.min(1, Math.max(0, next[k]))
    next.minRoundness = Math.min(1, Math.max(0.01, next.minRoundness))
    next.purity = Math.min(1, Math.max(-1, next.purity))
    next.textureScale = Math.min(10, Math.max(0.01, next.textureScale))
    next.smoothing = Math.min(1, Math.max(0, next.smoothing))
    next.textureDepth = Math.min(1, Math.max(0, next.textureDepth))
    next.textureBrightness = Math.round(Math.min(150, Math.max(-150, next.textureBrightness)))
    next.textureContrast = Math.round(Math.min(100, Math.max(-50, next.textureContrast)))
    next.fadeSteps = Object.fromEntries(Object.entries(next.fadeSteps).map(([k, v]) => [k, Math.round(Math.min(9999, Math.max(1, v)))])) as BrushSettings['fadeSteps']
    return { [key]: next } as Partial<typeof s>
  })
  viewport.invalidate()
}

export function applyBrushPreset(p: BrushPreset): void {
  const key = brushKey()
  store.set((s) => ({ [key]: appliedSettings(p, s[key]) }) as Partial<typeof s>)
  viewport.invalidate()
}

export function saveBrushPreset(name: string, keepsSize: boolean): void {
  const key = brushKey()
  const settings = store.state[key]
  const next = [...store.state.userBrushes, { id: `user/${store.state.userBrushes.length}/${name}`, name, group: 'My Brushes', settings, user: true, keepsSize }]
  store.set({ userBrushes: next })
  saveUserPresets(next)
}

export function deleteBrushPreset(id: string): void {
  const next = store.state.userBrushes.filter((p) => p.id !== id).map((p, i) => ({ ...p, id: `user/${i}/${p.name}` }))
  store.set({ userBrushes: next })
  saveUserPresets(next)
}

export async function sampleBrushTip(): Promise<{ w: number; h: number; data: Uint8Array } | null> {
  const doc = store.doc
  if (!doc) return null
  const canvas = { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height }
  const rect = doc.selection ? intersect(doc.selection, canvas) : canvas
  if (rect.w <= 0 || rect.h <= 0 || rect.w > 5000 || rect.h > 5000) {
    notify('refusal', 'Could not define the brush: select an area up to 5000 pixels on a side.')
    return null
  }
  const tip = coverageFrom(await doc.readComposite(rect, 0), rect.w, rect.h)
  if (!tip) notify('refusal', 'Could not define the brush because the selected area is empty.')
  return tip
}

export function defineBrushPreset(name: string, sampled: { w: number; h: number; data: Uint8Array }): void {
  const tip: BrushTip = { id: `tip-${Date.now().toString(36)}`, name, ...sampled }
  const tips = [...store.state.brushTips, tip]
  if (!saveBrushTips(tips)) store.set({ status: 'The brush tip is too large to keep after a reload; it works in this session.' })
  store.set({ brushTips: tips })
  const key = brushKey()
  const size = Math.min(2500, Math.max(tip.w, tip.h))
  store.set((s) => ({ [key]: { ...s[key], tip: tip.id, size, spacing: 0.25, angle: 0, roundness: 1 } }) as Partial<typeof s>)
  saveBrushPreset(name, true)
  viewport.invalidate()
}

export async function importBrushes(): Promise<void> {
  const file = await pickFile([{ description: 'Photoshop brushes', accept: { 'application/octet-stream': ['.abr'] } }])
  if (!file) return
  let parsed
  try {
    parsed = parseAbr(new Uint8Array(await file.arrayBuffer()))
  } catch (e) {
    notify('refusal', `Could not import ${file.name}: ${(e as Error).message}.`)
    return
  }
  const group = file.name.replace(/\.abr$/i, '')
  const stamp = Date.now().toString(36)
  const tips: BrushTip[] = []
  const presets: BrushPreset[] = []
  const base = store.state.brush
  parsed.tips.forEach((t, i) => {
    const rgba = new Uint8Array(t.w * t.h * 4)
    for (let k = 0; k < t.w * t.h; k++) {
      const v = 255 - t.data[k]!
      rgba.set([v, v, v, 255], k * 4)
    }
    const cov = coverageFrom(rgba, t.w, t.h)
    if (!cov) return
    const tip: BrushTip = { id: `abr-${stamp}-${i}`, name: t.name, ...cov }
    tips.push(tip)
    const size = Math.round(Math.min(2500, Math.max(1, t.diameter ?? Math.max(t.w, t.h))))
    const settings: BrushSettings = { ...base, tip: tip.id, size, spacing: t.spacing ?? 0.25, angle: 0, roundness: 1 }
    presets.push({ id: '', name: t.name, group, settings, user: true, keepsSize: true })
  })
  if (tips.length === 0) {
    notify('refusal', `${file.name} has no brush tips that could be read.${parsed.notes.length ? ` ${parsed.notes.join('; ')}.` : ''}`)
    return
  }
  const allTips = [...store.state.brushTips, ...tips]
  const kept = saveBrushTips(allTips)
  const users = [...store.state.userBrushes, ...presets].map((p, i) => ({ ...p, id: `user/${i}/${p.name}` }))
  store.set({ brushTips: allTips, userBrushes: users })
  saveUserPresets(users)
  const partial = parsed.notes.length ? ` Partly imported: ${parsed.notes.join('; ')}.` : ''
  const lost = kept ? '' : ' The tips are too large to keep after a reload; they work in this session.'
  notify(partial ? 'refusal' : 'info', `Imported ${tips.length} brush${tips.length === 1 ? '' : 'es'} from ${file.name} (ABR ${parsed.version}) into “${group}”.${partial}${lost}`)
}

