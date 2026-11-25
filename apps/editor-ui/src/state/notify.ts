import { store } from './store.ts'

export type NoticeKind = 'refusal' | 'info' | 'status'

let next = 0

export function notify(kind: NoticeKind, text: string): void {
  if (kind === 'status' || !text) {
    store.set({ status: text })
    return
  }
  next += 1
  store.set({ status: text, notice: { kind, text, id: next } })
}

export function dismissNotice(id: number): void {
  if (store.state.notice?.id === id) store.set({ notice: null })
}
