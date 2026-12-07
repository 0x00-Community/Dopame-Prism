import type { DocumentSession } from '../../session/session.ts'
import type { JournalEntry, KeptFile } from '../../model/types.ts'

export interface DocsState {
  readonly gpuAdapter: string | null
  readonly cpu: boolean
  readonly gpuError: string | null
  readonly backend: { runtime: string; worker: string; ram: number } | null
  readonly docs: readonly DocumentSession[]
  readonly activeDoc: string | null
  readonly hud: boolean
  readonly journals: readonly JournalEntry[]
  readonly journalNote: string | null
  readonly keptFiles: readonly KeptFile[]
  readonly keptFromRecover: boolean
}

export const DOCS_DEFAULTS: DocsState = {
  gpuAdapter: null,
  cpu: false,
  gpuError: null,
  backend: null,
  docs: [],
  activeDoc: null,
  hud: false,
  journals: [],
  journalNote: null,
  keptFiles: [],
  keptFromRecover: false,
}
