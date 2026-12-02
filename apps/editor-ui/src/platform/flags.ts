export interface GpuDebugFlags {
  readonly probe: { readonly x: number; readonly y: number } | null
  readonly prefixCache: boolean
  readonly prefixVerify: boolean
  readonly pageDelay: readonly [number, number] | null
}

export interface DebugFlags {
  readonly cpu: boolean
  readonly perf: boolean
  readonly budgetMiB: number | null
  readonly newDocument: { readonly width: number; readonly height: number } | null
  readonly gpu: GpuDebugFlags
}

export const NO_GPU_DEBUG: GpuDebugFlags = { probe: null, prefixCache: true, prefixVerify: false, pageDelay: null }

export function parseFlags(search: string): DebugFlags {
  const params = new URLSearchParams(search)
  const probe = params.get('probe')?.split(',').map(Number)
  const delay = params.get('pagedelay')?.split('-').map(Number)
  const budget = Number(params.get('budget'))
  const size = params.get('new')
  const [w, h] = size ? size.split('x').map(Number) : []
  return {
    cpu: params.has('cpu'),
    perf: params.has('perf'),
    budgetMiB: budget > 0 ? budget : null,
    newDocument: size ? { width: w || 1920, height: h || 1080 } : null,
    gpu: {
      probe: probe?.length === 2 && probe.every(Number.isFinite) ? { x: probe[0]!, y: probe[1]! } : null,
      prefixCache: params.get('prefix') !== '0',
      prefixVerify: params.has('prefixverify'),
      pageDelay: delay && delay.every((v) => Number.isFinite(v) && v >= 0) ? [delay[0]!, delay[1] ?? delay[0]!] : null,
    },
  }
}

let parsed: DebugFlags | null = null

export function debugFlags(): DebugFlags {
  parsed ??= parseFlags(globalThis.location?.search ?? '')
  return parsed
}
