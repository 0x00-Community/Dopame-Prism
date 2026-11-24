export interface PenInput {
  readonly pressure: number
  readonly tiltX: number
  readonly tiltY: number
  readonly twist: number
}

export const FULL_PEN: PenInput = { pressure: 1, tiltX: 0, tiltY: 0, twist: 0 }

export const INPUT_STRIDE = 5

export function penOf(e: {
  readonly pointerType: string
  readonly pressure: number
  readonly tiltX?: number
  readonly tiltY?: number
  readonly twist?: number
}): PenInput {
  if (e.pointerType !== 'pen' && e.pointerType !== 'touch') return FULL_PEN
  return { pressure: Math.min(1, Math.max(0, e.pressure)), tiltX: e.tiltX ?? 0, tiltY: e.tiltY ?? 0, twist: e.twist ?? 0 }
}

export interface PoseSettings {
  readonly pose: boolean
  readonly poseTiltX: number
  readonly poseTiltY: number
  readonly poseOverrideTilt: boolean
  readonly posePressure: number
  readonly poseOverridePressure: boolean
  readonly poseRotation: number
  readonly poseOverrideRotation: boolean
}

export function isPenEvent(e: { readonly pointerType: string }): boolean {
  return e.pointerType === 'pen' || e.pointerType === 'touch'
}

export function posed(pen: PenInput, fromPen: boolean, s: PoseSettings): PenInput {
  if (!s.pose) return pen
  const tilt = !fromPen || s.poseOverrideTilt
  const pressure = !fromPen || s.poseOverridePressure
  const rotation = !fromPen || s.poseOverrideRotation
  return {
    pressure: pressure ? s.posePressure : pen.pressure,
    tiltX: tilt ? s.poseTiltX * 0.9 : pen.tiltX,
    tiltY: tilt ? s.poseTiltY * 0.9 : pen.tiltY,
    twist: rotation ? s.poseRotation : pen.twist,
  }
}

export class DabPath {
  readonly spacing: number
  readonly size: number
  readonly all: number[] = []
  readonly inputs: number[] = []
  recent: number[] = []
  #lastX = 0
  #lastY = 0
  #lastPen: PenInput = FULL_PEN
  #direction = 0
  #started = false
  #remaining = 0

  constructor(
    size: number,
    spacingRatio = 0.25,
    readonly sizeAt: ((pressure: number, tiltX: number, tiltY: number, index: number) => number) | null = null,
  ) {
    this.spacing = Math.max(1, size * spacingRatio)
    this.size = size
  }

  #step(pressure: number, tiltX: number, tiltY: number): number {
    if (!this.sizeAt) return this.spacing
    const scale = this.sizeAt(pressure, tiltX, tiltY, this.all.length / 2)
    return this.size * scale < 1 ? this.spacing : Math.max(1, this.spacing * scale)
  }

  get last(): { x: number; y: number } | null {
    return this.#started ? { x: this.#lastX, y: this.#lastY } : null
  }

  add(x: number, y: number, pen: PenInput = FULL_PEN): number[] {
    const out: number[] = []
    this.recent = []
    if (!this.#started) {
      this.#started = true
      this.#lastX = x
      this.#lastY = y
      this.#lastPen = pen
      this.#emit(out, x, y, pen.pressure, pen.tiltX, pen.tiltY, pen.twist)
      this.#remaining = this.#step(pen.pressure, pen.tiltX, pen.tiltY)
      return out
    }
    const dx = x - this.#lastX
    const dy = y - this.#lastY
    const length = Math.hypot(dx, dy)
    if (length === 0) return out
    this.#direction = (Math.atan2(-dy, dx) * 180) / Math.PI
    const p0 = this.#lastPen
    let travelled = this.#remaining
    while (travelled <= length) {
      const t = travelled / length
      const mix = (a: number, b: number) => a + (b - a) * t
      const pressure = mix(p0.pressure, pen.pressure)
      const tiltX = mix(p0.tiltX, pen.tiltX)
      const tiltY = mix(p0.tiltY, pen.tiltY)
      const twist = p0.twist + ((((pen.twist - p0.twist + 540) % 360) + 360) % 360 - 180) * t
      this.#emit(out, this.#lastX + dx * t, this.#lastY + dy * t, pressure, tiltX, tiltY, twist)
      travelled += this.#step(pressure, tiltX, tiltY)
    }
    this.#remaining = travelled - length
    this.#lastX = x
    this.#lastY = y
    this.#lastPen = pen
    return out
  }

  hold(pen: PenInput = this.#lastPen): number[] {
    const out: number[] = []
    this.recent = []
    if (!this.#started) return out
    this.#emit(out, this.#lastX, this.#lastY, pen.pressure, pen.tiltX, pen.tiltY, pen.twist)
    return out
  }

  #emit(out: number[], x: number, y: number, pressure: number, tiltX: number, tiltY: number, twist: number): void {
    out.push(x, y)
    this.all.push(x, y)
    this.recent.push(pressure, tiltX, tiltY, this.#direction, twist)
    this.inputs.push(pressure, tiltX, tiltY, this.#direction, twist)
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
  readonly inputs: number[] = []
  recent: number[] = []
  #prev: { x: number; y: number } | null = null
  #dir: [number, number] = [1, 0]

  constructor(
    readonly size: number,
    readonly settings: ScatterSettings,
    readonly random: () => number = Math.random,
  ) {}

  apply(dabs: readonly number[], inputs: readonly number[] = []): number[] {
    const out: number[] = []
    this.recent = []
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
      const input = inputs.length > 0 ? inputs.slice((i / 2) * INPUT_STRIDE, (i / 2) * INPUT_STRIDE + INPUT_STRIDE) : [1, 0, 0, 0, 0]
      const n = Math.max(1, Math.round(count * (1 - countJitter * this.random())))
      for (let k = 0; k < n; k++) {
        if (bothAxes) {
          out.push(x + (this.random() * 2 - 1) * reach, y + (this.random() * 2 - 1) * reach)
        } else {
          const off = (this.random() * 2 - 1) * reach
          out.push(x - this.#dir[1] * off, y + this.#dir[0] * off)
        }
        this.recent.push(...input)
      }
    }
    this.all.push(...out)
    this.inputs.push(...this.recent)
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

export type DynControl = 'off' | 'fade' | 'pressure' | 'tilt'
export type AngleControl = DynControl | 'direction' | 'initial' | 'rotation'
export type DynTarget = 'size' | 'angle' | 'roundness' | 'opacity' | 'flow'

export interface DynamicsSettings {
  readonly dynamics: boolean
  readonly flipX: boolean
  readonly flipY: boolean
  readonly flipXJitter: boolean
  readonly flipYJitter: boolean
  readonly sizeJitter: number
  readonly minDiameter: number
  readonly angleJitter: number
  readonly roundnessJitter: number
  readonly minRoundness: number
  readonly transfer: boolean
  readonly flowJitter: number
  readonly minFlow: number
  readonly opacityJitter: number
  readonly minOpacity: number
  readonly sizeControl: DynControl
  readonly angleControl: AngleControl
  readonly roundnessControl: DynControl
  readonly opacityControl: DynControl
  readonly flowControl: DynControl
  readonly fadeSteps: Readonly<Record<DynTarget, number>>
  readonly pressureSize: boolean
  readonly pressureOpacity: boolean
}

export const SHAPE_STRIDE = 5

export function effectiveDynamics<T extends DynamicsSettings>(d: T): T {
  if (!d.pressureSize && !d.pressureOpacity) return d
  return {
    ...d,
    ...(d.pressureSize ? { dynamics: true, sizeControl: 'pressure' as const, ...(d.dynamics ? {} : { sizeJitter: 0, angleJitter: 0, roundnessJitter: 0, angleControl: 'off' as const, roundnessControl: 'off' as const }) } : {}),
    ...(d.pressureOpacity ? { transfer: true, opacityControl: 'pressure' as const, ...(d.transfer ? {} : { flowJitter: 0, opacityJitter: 0, flowControl: 'off' as const }) } : {}),
  }
}

export function hasDynamics(settings: DynamicsSettings): boolean {
  const d = effectiveDynamics(settings)
  const shape = d.dynamics && (d.sizeJitter > 0 || d.angleJitter > 0 || d.roundnessJitter > 0 || d.sizeControl !== 'off' || d.angleControl !== 'off' || d.roundnessControl !== 'off')
  const transfer = d.transfer && (d.flowJitter > 0 || d.opacityJitter > 0 || d.flowControl !== 'off' || d.opacityControl !== 'off')
  const flips = d.flipX || d.flipY || (d.dynamics && (d.flipXJitter || d.flipYJitter))
  return shape || transfer || flips
}

export function usesPen(settings: DynamicsSettings): boolean {
  const d = effectiveDynamics(settings)
  const pen = (c: AngleControl) => c === 'pressure' || c === 'tilt'
  return (d.dynamics && (pen(d.sizeControl) || pen(d.angleControl) || pen(d.roundnessControl))) || (d.transfer && (pen(d.opacityControl) || pen(d.flowControl)))
}

function tiltAmount(tiltX: number, tiltY: number): number {
  return Math.max(0, 1 - Math.min(90, Math.hypot(tiltX, tiltY)) / 90)
}

export class DabShaper {
  readonly all: number[] = []
  readonly settings: DynamicsSettings
  #index = 0
  #initial: number | null = null

  constructor(
    settings: DynamicsSettings,
    readonly random: () => number = Math.random,
    readonly diameter = Infinity,
  ) {
    this.settings = effectiveDynamics(settings)
  }

  sizeScale(pressure: number, tiltX: number, tiltY: number, index: number): number {
    const d = this.settings
    if (!d.dynamics || d.sizeControl === 'off') return 1
    const c = d.sizeControl === 'pressure' ? pressure : d.sizeControl === 'tilt' ? tiltAmount(tiltX, tiltY) : Math.max(0, 1 - index / Math.max(1, d.fadeSteps.size))
    return Math.max(0.01, d.minDiameter + (1 - d.minDiameter) * c)
  }

  apply(dabs: readonly number[], inputs: readonly number[] = []): number[] {
    const out: number[] = []
    const d = this.settings
    for (let i = 0; i + 1 < dabs.length; i += 2) {
      const k = (i / 2) * INPUT_STRIDE
      const pressure = inputs[k] ?? 1
      const tiltX = inputs[k + 1] ?? 0
      const tiltY = inputs[k + 2] ?? 0
      const direction = inputs[k + 3] ?? 0
      const twist = inputs[k + 4] ?? 0
      if (this.#initial === null && this.#index > 0 && direction !== 0) this.#initial = direction
      const control = (c: DynControl, target: DynTarget) =>
        c === 'pressure' ? pressure : c === 'tilt' ? tiltAmount(tiltX, tiltY) : c === 'fade' ? Math.max(0, 1 - this.#index / Math.max(1, d.fadeSteps[target])) : 1
      let size = 1
      let angle = 0
      let roundness = 1
      let flow = 1
      let opacity = 1
      if (d.dynamics) {
        const floor = d.minDiameter
        const sized = d.sizeControl === 'off' ? 1 : floor + (1 - floor) * control(d.sizeControl, 'size')
        size = Math.max(0.01, Math.max(floor, sized * (1 - d.sizeJitter * this.random())))
        const ac = d.angleControl
        const base =
          ac === 'direction'
            ? direction
            : ac === 'rotation'
              ? -twist
            : ac === 'initial'
              ? (this.#initial ?? direction)
              : ac === 'tilt'
                ? (Math.atan2(-tiltY, tiltX) * 180) / Math.PI
                : ac === 'off'
                  ? 0
                  : (1 - control(ac, 'angle')) * 360
        angle = base + (this.random() * 2 - 1) * d.angleJitter * 180
        angle = ((((angle + 180) % 360) + 360) % 360) - 180
        const rfloor = d.minRoundness
        const rounded = d.roundnessControl === 'off' ? 1 : rfloor + (1 - rfloor) * control(d.roundnessControl, 'roundness')
        roundness = Math.max(0.01, Math.max(rfloor, rounded * (1 - d.roundnessJitter * this.random())))
      }
      if (d.transfer) {
        const fc = d.flowControl === 'off' ? 1 : control(d.flowControl, 'flow')
        flow = Math.max(d.minFlow, fc * (1 - d.flowJitter * this.random()))
        const oc = d.opacityControl === 'off' ? 1 : control(d.opacityControl, 'opacity')
        opacity = Math.max(d.minOpacity, oc * (1 - d.opacityJitter * this.random()))
      }
      const fx = d.flipX !== (d.dynamics && d.flipXJitter && this.random() < 0.5)
      const fy = d.flipY !== (d.dynamics && d.flipYJitter && this.random() < 0.5)
      if (fx) angle = angle > 0 ? angle - 180 : angle + 180
      if (fx !== fy) roundness = -roundness
      out.push(size, size * this.diameter < 1 ? 0 : flow, angle, roundness, opacity)
      this.#index++
    }
    this.all.push(...out)
    return out
  }

  wire(): { dab_shapes: number[]; dab_opacity?: number[] } {
    return wireShapes(this.all)
  }
}

export function wireShapes(all: readonly number[]): { dab_shapes: number[]; dab_opacity?: number[] } {
  const shapes: number[] = []
  const opacity: number[] = []
  let varies = false
  for (let i = 0; i < all.length; i += SHAPE_STRIDE) {
    shapes.push(all[i]!, all[i + 1]!, all[i + 2]!, all[i + 3]!)
    const o = all[i + 4]!
    opacity.push(o)
    if (o < 1) varies = true
  }
  return varies ? { dab_shapes: shapes, dab_opacity: opacity } : { dab_shapes: shapes }
}
