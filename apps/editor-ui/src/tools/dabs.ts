export class DabPath {
  readonly spacing: number
  readonly all: number[] = []
  #lastX = 0
  #lastY = 0
  #started = false
  #carry = 0

  constructor(size: number, spacingRatio = 0.25) {
    this.spacing = Math.max(1, size * spacingRatio)
  }

  get last(): { x: number; y: number } | null {
    return this.#started ? { x: this.#lastX, y: this.#lastY } : null
  }

  add(x: number, y: number): number[] {
    const out: number[] = []
    if (!this.#started) {
      this.#started = true
      this.#lastX = x
      this.#lastY = y
      this.#carry = 0
      out.push(x, y)
      this.all.push(x, y)
      return out
    }
    const dx = x - this.#lastX
    const dy = y - this.#lastY
    const length = Math.hypot(dx, dy)
    if (length === 0) return out
    let travelled = this.spacing - this.#carry
    while (travelled <= length) {
      const t = travelled / length
      const px = this.#lastX + dx * t
      const py = this.#lastY + dy * t
      out.push(px, py)
      this.all.push(px, py)
      travelled += this.spacing
    }
    this.#carry = length - (travelled - this.spacing)
    this.#lastX = x
    this.#lastY = y
    return out
  }
}

export interface ScatterSettings {
  readonly scatter: number
  readonly bothAxes: boolean
  readonly count: number
  readonly countJitter: number
}

export class ScatterDabs {
  readonly all: number[] = []
  #prev: { x: number; y: number } | null = null
  #dir: [number, number] = [1, 0]

  constructor(
    readonly size: number,
    readonly settings: ScatterSettings,
    readonly random: () => number = Math.random,
  ) {}

  apply(dabs: readonly number[]): number[] {
    const out: number[] = []
    const { scatter, bothAxes, count, countJitter } = this.settings
    const reach = scatter * this.size
    for (let i = 0; i + 1 < dabs.length; i += 2) {
      const x = dabs[i]!
      const y = dabs[i + 1]!
      if (this.#prev) {
        const dx = x - this.#prev.x
        const dy = y - this.#prev.y
        const len = Math.hypot(dx, dy)
        if (len > 0) this.#dir = [dx / len, dy / len]
      }
      this.#prev = { x, y }
      const n = Math.max(1, Math.round(count * (1 - countJitter * this.random())))
      for (let k = 0; k < n; k++) {
        if (bothAxes) {
          out.push(x + (this.random() * 2 - 1) * reach, y + (this.random() * 2 - 1) * reach)
        } else {
          const off = (this.random() * 2 - 1) * reach
          out.push(x - this.#dir[1] * off, y + this.#dir[0] * off)
        }
      }
    }
    this.all.push(...out)
    return out
  }
}

export function seeded(seed: number): () => number {
  let s = seed >>> 0
  return () => {
    s = (Math.imul(s, 1664525) + 1013904223) >>> 0
    return s / 4294967296
  }
}

export interface DynamicsSettings {
  readonly dynamics: boolean
  readonly sizeJitter: number
  readonly minDiameter: number
  readonly angleJitter: number
  readonly roundnessJitter: number
  readonly minRoundness: number
  readonly transfer: boolean
  readonly flowJitter: number
}

export function hasDynamics(d: DynamicsSettings): boolean {
  return (d.dynamics && (d.sizeJitter > 0 || d.angleJitter > 0 || d.roundnessJitter > 0)) || (d.transfer && d.flowJitter > 0)
}

export class DabShaper {
  readonly all: number[] = []

  constructor(
    readonly settings: DynamicsSettings,
    readonly random: () => number = Math.random,
  ) {}

  apply(dabs: readonly number[]): number[] {
    const out: number[] = []
    const d = this.settings
    for (let i = 0; i + 1 < dabs.length; i += 2) {
      let size = 1
      let angle = 0
      let roundness = 1
      let flow = 1
      if (d.dynamics) {
        size = Math.max(0.01, Math.max(d.minDiameter, 1 - d.sizeJitter * this.random()))
        angle = (this.random() * 2 - 1) * d.angleJitter * 180
        roundness = Math.max(0.01, Math.max(d.minRoundness, 1 - d.roundnessJitter * this.random()))
      }
      if (d.transfer) flow = 1 - d.flowJitter * this.random()
      out.push(size, flow, angle, roundness)
    }
    this.all.push(...out)
    return out
  }
}
