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

export interface ToolMemory {
  readonly tool?: string
  readonly groupTool?: Readonly<Record<string, string>>
  readonly fg?: readonly [number, number, number]
  readonly bg?: readonly [number, number, number]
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
    return {
      ...(typeof o.tool === 'string' ? { tool: o.tool } : {}),
      ...(groups.length ? { groupTool: Object.fromEntries(groups) } : {}),
      ...(fg ? { fg } : {}),
      ...(bg ? { bg } : {}),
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
