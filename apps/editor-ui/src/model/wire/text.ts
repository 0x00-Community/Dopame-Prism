import type { Rgb } from './style.ts'

export type TextAlign = 'left' | 'center' | 'right'

export type TextStyle = 'Regular' | 'Bold' | 'Italic' | 'Bold Italic'

export type TextAntialias = 'sharp' | 'crisp' | 'strong' | 'smooth'

export interface TextRun {
  readonly length: number
  readonly font?: string
  readonly size?: number
  readonly color?: Rgb
  readonly tracking?: number
  readonly baseline_shift?: number
  readonly faux_bold?: boolean
  readonly faux_italic?: boolean
  readonly underline?: boolean
  readonly strike?: boolean
  readonly upright_roman?: boolean
  readonly tcy?: boolean
}

export interface TextSpec {
  readonly content: string
  readonly font: string
  readonly size: number
  readonly color: Rgb
  readonly x: number
  readonly y: number
  readonly align: TextAlign
  readonly leading: number
  readonly antialias: boolean
  readonly aa?: TextAntialias
  readonly box?: { readonly w: number; readonly h: number }
  readonly tracking?: number
  readonly justify?: boolean
  readonly warp?: import('../geometry/warpStyles.ts').TextWarp
  readonly vertical?: boolean
  readonly runs?: readonly TextRun[]
}
