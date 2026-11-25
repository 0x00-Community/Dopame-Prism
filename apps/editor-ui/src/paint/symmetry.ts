import { SHAPE_STRIDE } from './dabs.ts'

export type SymmetryMode = 'off' | 'vertical' | 'horizontal' | 'dual' | 'diagonal' | 'radial' | 'mandala'

export interface SymmetrySettings {
  readonly mode: SymmetryMode
  readonly segments: number
  readonly cx: number
  readonly cy: number
  readonly angle: number
}

export const NO_SYMMETRY: SymmetrySettings = { mode: 'off', segments: 6, cx: 0.5, cy: 0.5, angle: 0 }

export const SYMMETRY_MODES: readonly { readonly id: SymmetryMode; readonly label: string }[] = [
  { id: 'vertical', label: 'Vertical' },
  { id: 'horizontal', label: 'Horizontal' },
  { id: 'dual', label: 'Dual Axis' },
  { id: 'diagonal', label: 'Diagonal' },
  { id: 'radial', label: 'Radial' },
  { id: 'mandala', label: 'Mandala' },
]

export const SYMMETRY_TOOLS: readonly string[] = ['brush', 'pencil', 'eraser']

export const MAX_SEGMENTS = 12

export interface SymmetryCopy {
  readonly reflect: boolean
  readonly deg: number
}

export function symmetryCopies(s: SymmetrySettings): SymmetryCopy[] {
  const a = s.angle
  const n = Math.max(2, Math.min(MAX_SEGMENTS, Math.round(s.segments)))
  const rot = (deg: number): SymmetryCopy => ({ reflect: false, deg })
  const ref = (deg: number): SymmetryCopy => ({ reflect: true, deg })
  switch (s.mode) {
    case 'vertical':
      return [rot(0), ref(90 + a)]
    case 'horizontal':
      return [rot(0), ref(a)]
    case 'dual':
      return [rot(0), ref(90 + a), ref(a), rot(180)]
    case 'diagonal':
      return [rot(0), ref(a - 45)]
    case 'radial':
      return Array.from({ length: n }, (_, k) => rot((k * 360) / n))
    case 'mandala':
      return [...Array.from({ length: n }, (_, k) => rot((k * 360) / n)), ...Array.from({ length: n }, (_, k) => ref(a + 90 + (k * 180) / n))]
    case 'off':
      return [rot(0)]
  }
}

export interface SymmetryGuide {
  readonly center: readonly [number, number]
  readonly lines: readonly number[]
  readonly rays: readonly number[]
}

export function symmetryGuide(s: SymmetrySettings, width: number, height: number): SymmetryGuide | null {
  if (s.mode === 'off') return null
  const center = [s.cx * width, s.cy * height] as const
  const n = Math.max(2, Math.min(MAX_SEGMENTS, Math.round(s.segments)))
  if (s.mode === 'radial') return { center, lines: [], rays: Array.from({ length: n }, (_, k) => s.angle - 90 + (k * 360) / n) }
  const lines = symmetryCopies(s)
    .filter((c) => c.reflect)
    .map((c) => c.deg)
  return { center, lines, rays: [] }
}

function wrapDeg(deg: number): number {
  return ((((deg + 180) % 360) + 360) % 360) - 180
}

export class SymmetryDabs {
  readonly dabs: number[] = []
  readonly shapes: number[] = []
  readonly copies: readonly SymmetryCopy[]
  readonly #cx: number
  readonly #cy: number

  constructor(
    settings: SymmetrySettings,
    width: number,
    height: number,
    readonly styleAngle: number,
    readonly shaped: boolean,
  ) {
    this.copies = symmetryCopies(settings)
    this.#cx = settings.cx * width
    this.#cy = settings.cy * height
  }

  apply(dabs: readonly number[], shapes?: readonly number[]): { dabs: number[]; shapes?: number[] } {
    const outDabs: number[] = []
    const outShapes: number[] = []
    const keepShapes = this.shaped || shapes !== undefined
    for (let i = 0; i + 1 < dabs.length; i += 2) {
      const x = dabs[i]! - this.#cx
      const y = dabs[i + 1]! - this.#cy
      const k = (i / 2) * SHAPE_STRIDE
      const size = shapes ? shapes[k]! : 1
      const flow = shapes ? shapes[k + 1]! : 1
      const angle = shapes ? shapes[k + 2]! : 0
      const roundness = shapes ? shapes[k + 3]! : 1
      const opacity = shapes ? shapes[k + 4]! : 1
      for (const c of this.copies) {
        const t = (c.deg * Math.PI) / 180
        if (c.reflect) {
          const cs = Math.cos(2 * t)
          const sn = Math.sin(2 * t)
          outDabs.push(this.#cx + x * cs + y * sn, this.#cy + x * sn - y * cs)
          if (keepShapes) outShapes.push(size, flow, wrapDeg(-2 * this.styleAngle - angle - 2 * c.deg), -roundness, opacity)
        } else {
          const cs = Math.cos(t)
          const sn = Math.sin(t)
          outDabs.push(this.#cx + x * cs - y * sn, this.#cy + x * sn + y * cs)
          if (keepShapes) outShapes.push(size, flow, wrapDeg(angle - c.deg), roundness, opacity)
        }
      }
    }
    this.dabs.push(...outDabs)
    if (!keepShapes) return { dabs: outDabs }
    this.shapes.push(...outShapes)
    return { dabs: outDabs, shapes: outShapes }
  }
}
