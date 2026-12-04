import type { Rgb } from './style.ts'
import type { Subpath } from './snapshot.ts'

export type TextAlign = 'left' | 'center' | 'right'

export type TextStyle = string

export interface FontFace {
  readonly style: string
  readonly postscript: string
  readonly weight: number
  readonly stretch: number
  readonly italic: boolean
  readonly file?: string
  readonly index?: number
}

export interface FontFamily {
  readonly family: string
  readonly styles: readonly FontFace[]
}

export interface FontsReply {
  readonly source: string
  readonly families: readonly FontFamily[]
  readonly family_count: number
  readonly face_count: number
  readonly enumerate_ms: number
  readonly cached: boolean
}

export type TextAntialias = 'sharp' | 'crisp' | 'strong' | 'smooth'

export type TextKerning = 'metrics' | 'optical' | number

export type TextCaps = 'normal' | 'small' | 'all'

export type TextPosition = 'normal' | 'super' | 'sub'

export interface TextCharacter {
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
  readonly kerning?: TextKerning
  readonly h_scale?: number
  readonly v_scale?: number
  readonly caps?: TextCaps
  readonly position?: TextPosition
  readonly ligatures?: boolean
  readonly dligatures?: boolean
  readonly contextual?: boolean
  readonly swash?: boolean
  readonly stylistic?: boolean
  readonly titling?: boolean
  readonly ordinals?: boolean
  readonly fractions?: boolean
  readonly oldstyle?: boolean
}

export interface TextRun extends TextCharacter {
  readonly length: number
}

export interface TextParagraph {
  readonly indent_left?: number
  readonly indent_right?: number
  readonly indent_first?: number
  readonly space_before?: number
  readonly space_after?: number
}

export type TextPathMode = 'on' | 'in'

export interface TextPath {
  readonly mode: TextPathMode
  readonly subpaths: readonly Subpath[]
  readonly start?: number
  readonly end?: number
  readonly flip?: boolean
}

export interface TextSpec extends Omit<TextCharacter, 'font' | 'size' | 'color'>, TextParagraph {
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
  readonly justify?: boolean
  readonly warp?: import('../geometry/warpStyles.ts').TextWarp
  readonly vertical?: boolean
  readonly runs?: readonly TextRun[]
  readonly path?: TextPath
}
