import type { SpotHealType } from '../model/ops.ts'

export const DEFAULT_EXTRAS: readonly string[] = ['historyBrush', 'blur', 'dodge']

const EXTRAS_KEY = 'dopame.toolbar.extras'

export function loadExtras(): readonly string[] {
  try {
    const v: unknown = JSON.parse(globalThis.localStorage?.getItem(EXTRAS_KEY) ?? 'null')
    return Array.isArray(v) ? v.filter((x): x is string => typeof x === 'string') : DEFAULT_EXTRAS
  } catch {
    return DEFAULT_EXTRAS
  }
}

export function saveExtras(extras: readonly string[]): void {
  try {
    globalThis.localStorage?.setItem(EXTRAS_KEY, JSON.stringify(extras))
  } catch {}
}

const MEMORY_KEY = 'dopame.toolbar.memory'

export interface ToolOptionsMemory {
  readonly size?: number
  readonly spot?: { readonly type: SpotHealType; readonly sampleAll: boolean }
  readonly remove?: { readonly sampleAll: boolean; readonly eachStroke: boolean }
}

export interface ToolMemory {
  readonly tool?: string
  readonly groupTool?: Readonly<Record<string, string>>
  readonly fg?: readonly [number, number, number]
  readonly bg?: readonly [number, number, number]
  readonly options?: ToolOptionsMemory
}

const SPOT_TYPES: readonly SpotHealType[] = ['content_aware', 'texture', 'proximity']

const record = (v: unknown): Record<string, unknown> | null => (v && typeof v === 'object' && !Array.isArray(v) ? (v as Record<string, unknown>) : null)

function optionsOf(v: unknown): ToolOptionsMemory | undefined {
  const o = record(v)
  if (!o) return undefined
  const spot = record(o.spot)
  const remove = record(o.remove)
  const type = SPOT_TYPES.find((t) => t === spot?.type)
  const out: ToolOptionsMemory = {
    ...(typeof o.size === 'number' && Number.isFinite(o.size) && o.size >= 1 && o.size <= 5000 ? { size: o.size } : {}),
    ...(type && typeof spot?.sampleAll === 'boolean' ? { spot: { type, sampleAll: spot.sampleAll } } : {}),
    ...(typeof remove?.sampleAll === 'boolean' && typeof remove.eachStroke === 'boolean' ? { remove: { sampleAll: remove.sampleAll, eachStroke: remove.eachStroke } } : {}),
  }
  return Object.keys(out).length ? out : undefined
}

const rgb = (v: unknown): readonly [number, number, number] | undefined =>
  Array.isArray(v) && v.length === 3 && v.every((c) => typeof c === 'number' && c >= 0 && c <= 255) ? [v[0], v[1], v[2]] : undefined

export function loadToolMemory(): ToolMemory {
  try {
    const v: unknown = JSON.parse(globalThis.localStorage?.getItem(MEMORY_KEY) ?? '{}')
    if (!v || typeof v !== 'object' || Array.isArray(v)) return {}
    const o = v as Record<string, unknown>
    const g = o.groupTool
    const groups = g && typeof g === 'object' && !Array.isArray(g) ? Object.entries(g).filter((e): e is [string, string] => typeof e[1] === 'string') : []
    const fg = rgb(o.fg)
    const bg = rgb(o.bg)
    const options = optionsOf(o.options)
    return {
      ...(typeof o.tool === 'string' ? { tool: o.tool } : {}),
      ...(groups.length ? { groupTool: Object.fromEntries(groups) } : {}),
      ...(fg ? { fg } : {}),
      ...(bg ? { bg } : {}),
      ...(options ? { options } : {}),
    }
  } catch {
    return {}
  }
}

export function saveToolMemory(memory: ToolMemory): void {
  try {
    globalThis.localStorage?.setItem(MEMORY_KEY, JSON.stringify(memory))
  } catch {}
}
