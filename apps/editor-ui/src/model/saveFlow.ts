import type { CompatReport } from './types.ts'

export interface SaveHistory {
  readonly opened: readonly string[]
  readonly originalIntact: boolean
  readonly accepted: readonly string[]
}

export type SameFile = 'yes' | 'maybe' | 'no'

export type WriteKind = 'save' | 'copy'

export interface TargetFacts {
  readonly original: SameFile
  readonly own: SameFile
  readonly lastSave: boolean
}

export interface EntryEvidence {
  readonly sameHandle: boolean
  readonly sameEntry: boolean
  readonly sameName: boolean
  readonly targetExists: boolean | null
}

export interface PrecheckInput {
  readonly report: CompatReport | null | undefined
  readonly overwritesOriginal: SameFile
  readonly sameTargetAsLastSave: boolean
  readonly history: SaveHistory
}

export interface Precheck {
  readonly unverified: readonly string[]
  readonly degraded: readonly string[]
  readonly lost: readonly string[]
}

export type SaveChoice = 'save' | 'copy' | 'cancel'

export type SaveStep =
  | { readonly kind: 'write'; readonly to: 'target' }
  | { readonly kind: 'ask'; readonly precheck: Precheck }
  | { readonly kind: 'pickCopy' }
  | { readonly kind: 'cancelled' }

export interface SaveState<H> {
  readonly original: H | null
  readonly savedTo: H | null
  readonly history: SaveHistory
}

const FRESH_HISTORY: SaveHistory = { opened: [], originalIntact: true, accepted: [] }

export function freshSaveState<H>(original: H | null = null, report?: CompatReport | null): SaveState<H> {
  return { original, savedTo: null, history: openedHistory(report) }
}

export function openedHistory(report: CompatReport | null | undefined): SaveHistory {
  return { opened: report ? [...report.degraded, ...report.lost] : [], originalIntact: true, accepted: [] }
}

export function exportItems(report: CompatReport | null | undefined): string[] {
  return report ? [...report.degraded, ...report.lost] : []
}

export function precheck(input: PrecheckInput): Precheck {
  const known = new Set(input.sameTargetAsLastSave ? input.history.accepted : [])
  const fresh = (items: readonly string[] | undefined) => (items ?? []).filter((item) => !known.has(item))
  return {
    unverified: input.overwritesOriginal !== 'no' && input.history.originalIntact ? fresh(input.history.opened) : [],
    degraded: fresh(input.report?.degraded),
    lost: fresh(input.report?.lost),
  }
}

export function needsAnswer(p: Precheck): boolean {
  return p.unverified.length + p.degraded.length + p.lost.length > 0
}

export function firstStep(p: Precheck, kind: WriteKind = 'save', own: SameFile = 'no', answered = false): SaveStep {
  if (kind === 'copy' && own !== 'no') return { kind: 'ask', precheck: p }
  return needsAnswer(p) && !answered ? { kind: 'ask', precheck: p } : { kind: 'write', to: 'target' }
}

export function sameFileVerdict(e: EntryEvidence): SameFile {
  if (e.sameHandle || e.sameEntry) return 'yes'
  return e.sameName && e.targetExists !== false ? 'maybe' : 'no'
}

export function sameName(a: string, b: string): boolean {
  return a.normalize('NFC').toLowerCase() === b.normalize('NFC').toLowerCase()
}

export function strongest(...verdicts: readonly SameFile[]): SameFile {
  return verdicts.includes('yes') ? 'yes' : verdicts.includes('maybe') ? 'maybe' : 'no'
}

export function afterCopy(history: SaveHistory, original: SameFile): SaveHistory {
  return original === 'yes' && history.originalIntact ? { ...history, originalIntact: false } : history
}

export function answer(choice: SaveChoice): SaveStep {
  if (choice === 'save') return { kind: 'write', to: 'target' }
  if (choice === 'copy') return { kind: 'pickCopy' }
  return { kind: 'cancelled' }
}

export function afterWrite(history: SaveHistory, report: CompatReport | null | undefined, overwroteOriginal: SameFile): SaveHistory {
  const accepted = [...exportItems(report), ...(overwroteOriginal === 'no' ? [] : history.opened)]
  return { opened: history.opened, originalIntact: history.originalIntact && overwroteOriginal !== 'yes', accepted }
}

export function copyName(name: string): string {
  const dot = name.lastIndexOf('.')
  return dot > 0 ? `${name.slice(0, dot)} copy${name.slice(dot)}` : `${name} copy`
}
