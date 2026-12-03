import { DOC_UI_KEYS, MODAL_DEFAULTS, type DocUiKey, type DocUiState } from './slices/modal.ts'
import { PAINT_DEFAULTS } from './slices/paint.ts'
import type { AppState } from './store.ts'

type DocUiMap = AppState['docUi']

function pick(s: Pick<AppState, DocUiKey>): DocUiState {
  return Object.fromEntries(DOC_UI_KEYS.map((k) => [k, s[k]])) as unknown as DocUiState
}

const DOC_UI_DEFAULTS: DocUiState = pick({ ...MODAL_DEFAULTS, ...PAINT_DEFAULTS })

function same(a: unknown, b: unknown): boolean {
  if (a === b) return true
  return Array.isArray(a) && Array.isArray(b) && a.length === b.length && a.every((v, i) => v === b[i])
}

function idle(ui: DocUiState): boolean {
  return DOC_UI_KEYS.every((k) => k === 'docStatus' || same(ui[k], DOC_UI_DEFAULTS[k]))
}

export function ownedStatus(s: Pick<AppState, 'status' | 'docStatus'>): string | null {
  return s.docStatus !== null && s.docStatus === s.status ? s.status : null
}

function only(map: DocUiMap, open: readonly string[]): DocUiMap {
  return Object.fromEntries(Object.entries(map).filter(([id]) => open.includes(id)))
}

export function switchDocUi(s: AppState, to: string | null, open: readonly string[], parked: string | null = null): Pick<AppState, DocUiKey | 'docUi' | 'status'> & Partial<Pick<AppState, 'notice'>> {
  const from = s.activeDoc
  const map: Record<string, DocUiState> = { ...s.docUi }
  if (from !== null) {
    const ui = { ...pick(s), docStatus: parked }
    if (idle(ui)) delete map[from]
    else map[from] = ui
  }
  const incoming = to !== null ? map[to] : undefined
  if (to !== null) delete map[to]
  const next = incoming ?? DOC_UI_DEFAULTS
  const owned = ownedStatus(s)
  const status = next.docStatus ?? (owned !== null ? '' : s.status)
  const notice = owned !== null && s.notice?.text === owned ? { notice: null } : {}
  return { ...next, status, ...notice, docUi: only(map, open) }
}

export function keepDocUi(s: AppState, open: readonly string[]): Pick<AppState, 'docUi'> {
  return { docUi: only(s.docUi, open) }
}

export function patchDocUi(s: AppState, id: string, patch: (ui: DocUiState) => Partial<DocUiState>): Partial<AppState> {
  if (s.activeDoc === id) return patch(pick(s))
  const ui = s.docUi[id]
  if (!ui) return {}
  const next = { ...ui, ...patch(ui) }
  const map: Record<string, DocUiState> = { ...s.docUi }
  if (idle(next)) delete map[id]
  else map[id] = next
  return { docUi: map }
}

export function renameDocUi(map: DocUiMap, from: string, to: string): DocUiMap {
  const ui = map[from]
  if (!ui) return map
  const rest: Record<string, DocUiState> = { ...map }
  delete rest[from]
  rest[to] = ui
  return rest
}
