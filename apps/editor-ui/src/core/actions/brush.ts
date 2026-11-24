import { appliedSettings, saveUserPresets, type BrushPreset } from '../brushPresets.ts'
import { store, type BrushSettings } from '../store.ts'
import { viewport } from './internal.ts'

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
