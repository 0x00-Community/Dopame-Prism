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

export interface CaFill {
  readonly sampling: Sampling
  readonly output: 'current' | 'new_layer'
  readonly brush: number
  readonly seed: number
  readonly version: number
}
