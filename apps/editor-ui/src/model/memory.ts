export interface HistoryMemory {
  readonly history_bytes: number
  readonly budget_bytes: number
  readonly budget_from: 'automatic' | 'preferences' | 'document'
  readonly snapshot_bytes: number
  readonly document_bytes: number
  readonly physical_bytes: number
}

export type HistorySourceRef = { readonly step: number } | { readonly snapshot: number }

const NBSP = '\u00a0'
const MIB = 2 ** 20
const GIB = 2 ** 30

export function formatBytes(bytes: number): string {
  if (bytes >= GIB) return `${(bytes / GIB).toFixed(1)}${NBSP}GiB`
  if (bytes >= 10 * MIB) return `${Math.round(bytes / MIB)}${NBSP}MiB`
  if (bytes > 0) return `${(bytes / MIB).toFixed(1)}${NBSP}MiB`
  return `0${NBSP}MiB`
}

export function historyMemoryLine(memory: HistoryMemory): string {
  const over = memory.history_bytes > memory.budget_bytes ? ' (over budget: the newest step is kept)' : ''
  return `History: ${formatBytes(memory.history_bytes)} of ${formatBytes(memory.budget_bytes)}${over}`
}

export function sumHistoryMemory(memories: readonly HistoryMemory[]): { history: number; snapshots: number } {
  return memories.reduce((acc, m) => ({ history: acc.history + m.history_bytes, snapshots: acc.snapshots + m.snapshot_bytes }), { history: 0, snapshots: 0 })
}
