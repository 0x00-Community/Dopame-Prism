export const MiB = 1024 * 1024
export const MIN_BUDGET = 512 * MiB
export const MAX_BUDGET = 8192 * MiB
export const FALLBACK_BUDGET = 2048 * MiB
export const MIN_OVERRIDE = 16 * MiB
export const DEFAULT_SHARE = 25
export const SLACK_PARTS = 16

export function budgetBytes(ram: number, percent: number, overrideMiB: number | null = null): number {
  if (overrideMiB !== null && overrideMiB > 0) return Math.max(MIN_OVERRIDE, Math.round(overrideMiB * MiB))
  if (!(ram > 0)) return FALLBACK_BUDGET
  const share = Math.max(1, Math.min(100, percent))
  return Math.max(MIN_BUDGET, Math.min(MAX_BUDGET, Math.floor((ram * share) / 100)))
}

export interface BudgetClaim {
  readonly held: number
  readonly floor: number
  readonly want: number
  readonly active: boolean
}

export function waterFill(capacity: number, items: ReadonlyArray<{ readonly floor: number; readonly want: number }>): number[] {
  const out = items.map((c) => c.floor)
  let left = capacity - out.reduce((n, v) => n + v, 0)
  if (left <= 0) return out
  const order = items.map((_, i) => i).sort((a, b) => items[a]!.want - items[a]!.floor - (items[b]!.want - items[b]!.floor))
  let n = order.length
  for (const i of order) {
    const extra = Math.max(0, items[i]!.want - items[i]!.floor)
    const give = Math.min(extra, Math.floor(left / n))
    out[i]! += give
    left -= give
    n--
  }
  return out
}

export function shareBudget(total: number, claims: readonly BudgetClaim[]): number[] {
  const out = claims.map(() => 0)
  const background = claims.map((_, i) => i).filter((i) => !claims[i]!.active)
  const reserved = background.reduce((n, i) => n + claims[i]!.floor, 0)
  let left = total
  for (let i = 0; i < claims.length; i++) {
    const c = claims[i]!
    if (!c.active) continue
    const grant = Math.max(c.floor, Math.min(c.want, left - reserved))
    out[i] = grant
    left -= grant
  }
  const shares = waterFill(Math.max(0, left), background.map((i) => claims[i]!))
  background.forEach((i, k) => (out[i] = shares[k]!))
  return out
}

export interface BudgetAccount {
  readonly label: string
  held(): number
  floor(active: boolean): number
  shrink(bytes: number, active: boolean): void
  background(): void
}

export interface BudgetReport {
  readonly total: number
  readonly used: number
  readonly accounts: ReadonlyArray<{ readonly label: string; readonly held: number; readonly active: boolean }>
}

export class GpuMemory {
  #total: number
  readonly #accounts = new Set<BudgetAccount>()
  #active: BudgetAccount | null = null
  #shrinks = 0

  constructor(total = FALLBACK_BUDGET) {
    this.#total = total
  }

  get total(): number {
    return this.#total
  }

  set total(bytes: number) {
    this.#total = bytes
    this.#squeeze(null, 0)
  }

  get used(): number {
    let n = 0
    for (const a of this.#accounts) n += a.held()
    return n
  }

  get shrinks(): number {
    return this.#shrinks
  }

  isActive(account: BudgetAccount): boolean {
    return this.#active === account
  }

  register(account: BudgetAccount): void {
    this.#accounts.add(account)
  }

  unregister(account: BudgetAccount): void {
    this.#accounts.delete(account)
    if (this.#active === account) this.#active = null
  }

  activate(account: BudgetAccount): boolean {
    if (this.#active === account || !this.#accounts.has(account)) return false
    const previous = this.#active
    this.#active = account
    previous?.background()
    this.#squeeze(null, 0)
    return true
  }

  request(account: BudgetAccount, bytes: number): boolean {
    if (this.used + bytes <= this.#total) return true
    this.#squeeze(account, bytes)
    return this.used + bytes <= this.#total
  }

  report(): BudgetReport {
    return { total: this.#total, used: this.used, accounts: [...this.#accounts].map((a) => ({ label: a.label, held: a.held(), active: a === this.#active })) }
  }

  #squeeze(asker: BudgetAccount | null, extra: number): void {
    const accounts = [...this.#accounts]
    const claims = accounts.map((a) => {
      const active = a === this.#active
      const held = a.held()
      return { held, floor: Math.min(held, a.floor(active)), want: held + (a === asker ? extra + Math.floor(this.#total / SLACK_PARTS) : 0), active }
    })
    if (claims.reduce((n, c) => n + c.held, 0) + extra <= this.#total) return
    const shares = shareBudget(this.#total, claims)
    accounts.forEach((a, i) => {
      if (a === asker || claims[i]!.held <= shares[i]!) return
      this.#shrinks++
      a.shrink(shares[i]!, claims[i]!.active)
    })
  }
}
