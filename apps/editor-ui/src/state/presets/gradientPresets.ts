import type { GradientDef, StopColor } from '../../model/gradient.ts'
import { store } from '../store.ts'

const STORAGE_KEY = 'dopame.gradients'

const unit = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v) && v >= 0 && v <= 1

function stopColor(v: unknown): v is StopColor {
  if (v === 'fg' || v === 'bg') return true
  return Array.isArray(v) && v.length === 3 && v.every((c) => typeof c === 'number' && c >= 0 && c <= 255)
}

function validDef(v: unknown): v is GradientDef {
  if (typeof v !== 'object' || v === null) return false
  const d = v as Record<string, unknown>
  if (typeof d.name !== 'string' || !Array.isArray(d.colors) || !Array.isArray(d.opacities)) return false
  if (d.colors.length < 2 || d.opacities.length < 2 || d.colors.length > 64 || d.opacities.length > 64) return false
  const colorsOk = d.colors.every((s: unknown) => {
    const c = s as Record<string, unknown>
    return typeof s === 'object' && s !== null && unit(c.at) && unit(c.mid) && stopColor(c.color)
  })
  const opacitiesOk = d.opacities.every((s: unknown) => {
    const o = s as Record<string, unknown>
    return typeof s === 'object' && s !== null && unit(o.at) && unit(o.mid) && unit(o.opacity)
  })
  return colorsOk && opacitiesOk
}

export function loadGradientPresets(): void {
  let defs: GradientDef[] = []
  try {
    const raw = globalThis.localStorage?.getItem(STORAGE_KEY)
    const parsed: unknown = raw ? JSON.parse(raw) : null
    if (Array.isArray(parsed)) defs = parsed.filter(validDef)
  } catch {
    defs = []
  }
  store.set({ gradientPresets: defs })
}

function save(defs: readonly GradientDef[]): void {
  try {
    globalThis.localStorage?.setItem(STORAGE_KEY, JSON.stringify(defs))
  } catch {
  }
}

export function addGradientPreset(def: GradientDef): void {
  const next = [...store.state.gradientPresets, def]
  store.set({ gradientPresets: next })
  save(next)
}

export function removeGradientPreset(index: number): void {
  const next = store.state.gradientPresets.filter((_, i) => i !== index)
  store.set({ gradientPresets: next })
  save(next)
}
