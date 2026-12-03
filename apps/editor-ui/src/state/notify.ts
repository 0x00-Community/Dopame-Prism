import { store } from './store.ts'

export type NoticeKind = 'refusal' | 'info' | 'status'

export type NoticeScope = 'document' | 'app'

let next = 0

export function notify(kind: NoticeKind, text: string, scope: NoticeScope = kind === 'refusal' ? 'document' : 'app'): void {
  const docStatus = scope === 'document' && text ? text : null
  if (kind === 'status' || !text) {
    store.set({ status: text, docStatus })
    return
  }
  next += 1
  store.set({ status: text, docStatus, notice: { kind, text, id: next } })
}

export function hint(text: string): void {
  notify('status', text, 'document')
}

export function dismissNotice(id: number): void {
  if (store.state.notice?.id === id) store.set({ notice: null })
}
