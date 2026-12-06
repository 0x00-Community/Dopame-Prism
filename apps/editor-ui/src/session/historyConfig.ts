import { call } from '../platform/rpc.ts'

export interface HistorySettings {
  readonly limit: number
  readonly budgetBytes: number
}

export const DEFAULT_HISTORY: HistorySettings = { limit: 50, budgetBytes: 0 }

export class HistoryConfig {
  #settings: HistorySettings
  #automaticBudget = 0

  constructor(settings: HistorySettings = DEFAULT_HISTORY) {
    this.#settings = settings
  }

  get settings(): HistorySettings {
    return this.#settings
  }

  get automaticBudget(): number {
    return this.#automaticBudget
  }

  async apply(settings: HistorySettings = this.#settings): Promise<void> {
    this.#settings = settings
    const reply = await call<{ automatic_budget_bytes: number }>('history.configure', { limit: settings.limit, budget_bytes: settings.budgetBytes })
    this.#automaticBudget = reply.result.automatic_budget_bytes
  }
}
