interface Series {
  values: number[]
  next: number
}

const WINDOW = 240

export interface PerfSummary {
  readonly count: number
  readonly p50: number
  readonly p95: number
  readonly max: number
}

class Perf {
  readonly #series = new Map<string, Series>()
  #log = false
  #listeners = new Set<() => void>()

  enableLog(on: boolean): void {
    this.#log = on
  }

  get logging(): boolean {
    return this.#log
  }

  sample(name: string, ms: number): void {
    let series = this.#series.get(name)
    if (!series) {
      series = { values: [], next: 0 }
      this.#series.set(name, series)
    }
    if (series.values.length < WINDOW) series.values.push(ms)
    else series.values[series.next] = ms
    series.next = (series.next + 1) % WINDOW
  }

  span(kind: string, name: string, ms: number, detail: Record<string, unknown> = {}): void {
    this.sample(`${kind}:${name}`, ms)
    if (this.#log) console.log(`[perf] ${JSON.stringify({ kind, name, ms: +ms.toFixed(3), ...detail })}`)
  }

  summary(name: string): PerfSummary | null {
    const series = this.#series.get(name)
    if (!series || series.values.length === 0) return null
    const sorted = [...series.values].sort((a, b) => a - b)
    const at = (q: number) => sorted[Math.min(sorted.length - 1, Math.floor(q * sorted.length))]!
    return { count: sorted.length, p50: at(0.5), p95: at(0.95), max: sorted[sorted.length - 1]! }
  }

  all(): Record<string, PerfSummary> {
    const out: Record<string, PerfSummary> = {}
    for (const name of this.#series.keys()) {
      const s = this.summary(name)
      if (s) out[name] = s
    }
    return out
  }

  reset(): void {
    this.#series.clear()
  }

  notify(): void {
    for (const listener of this.#listeners) listener()
  }

  subscribe(listener: () => void): () => void {
    this.#listeners.add(listener)
    return () => this.#listeners.delete(listener)
  }
}

export const perf = new Perf()
