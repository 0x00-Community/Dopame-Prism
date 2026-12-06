import type { DisplayFactory } from '../model/display.ts'
import type { HistoryConfig } from './historyConfig.ts'

export interface SessionEnv {
  readonly display: DisplayFactory
  readonly history: HistoryConfig
}

let display: DisplayFactory | null = null
let history: HistoryConfig | null = null

export function setDisplayFactory(next: DisplayFactory): void {
  display = next
}

export function setHistoryConfig(next: HistoryConfig): void {
  history = next
}

export function historyConfig(): HistoryConfig {
  if (!history) throw new Error('The history configuration is not ready yet.')
  return history
}

export function displayFactory(): SessionEnv {
  if (!display) throw new Error('The display is not ready yet.')
  return { display, history: historyConfig() }
}
