export interface MeasureScale {
  readonly pixels: number
  readonly length: number
  readonly units: string
}

export interface Measurement {
  readonly label: string
  readonly time: string
  readonly document: string
  readonly source: 'Ruler Tool' | 'Selection' | 'Count Tool'
  readonly scale: string
  readonly count?: number
  readonly area?: number
  readonly perimeter?: number
  readonly length?: number
  readonly angle?: number
  readonly width?: number
  readonly height?: number
  readonly gray?: number
}

export type PurgeKind = 'clipboard' | 'histories' | 'all'

export type Sampling = 'auto' | 'rectangular' | 'custom'

export interface SelectMaskStroke {
  readonly kind: 'refine' | 'add' | 'subtract'
  readonly size: number
  readonly points: readonly number[]
}

export interface SelectMask {
  readonly tool: 'refine' | 'brush'
  readonly mode: 'add' | 'subtract'
  readonly size: number
  readonly strokes: readonly SelectMaskStroke[]
  readonly live: SelectMaskStroke | null
  readonly pending: SelectMaskStroke | null
}

export type CaColor = 'none' | 'default' | 'high' | 'very_high'
export type CaRotation = 'none' | 'low' | 'medium' | 'high' | 'full'

export interface CaFill {
  readonly sampling: Sampling
  readonly output: 'current' | 'new_layer'
  readonly brush: number
  readonly color: CaColor
  readonly rotation: CaRotation
  readonly scale: boolean
  readonly mirror: boolean
  readonly seed: number
  readonly version: number
}
