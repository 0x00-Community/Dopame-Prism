import type { ColorProfileInfo } from './colorProfile.ts'
import type { ExportFormat } from './types.ts'

const SIXTEEN: ReadonlySet<string> = new Set(['png', 'tiff', 'pgm', 'ppm', 'pam', 'raw', 'psd', 'psb', 'svg'])
const EMBEDS_ICC: ReadonlySet<string> = new Set(['png', 'tiff', 'jpeg', 'psd', 'psb'])
const SRGB = 'sRGB IEC61966-2.1'

export interface FormatOptions {
  readonly tgaBits?: number
  readonly gray?: boolean
}

export function exportBits(format: ExportFormat | 'pdf' | 'svg', depth: number, options: FormatOptions = {}): number {
  if (format === 'pbm') return 1
  if (format === 'tga' && options.tgaBits === 16 && !options.gray) return 5
  return SIXTEEN.has(format) ? depth : 8
}

export interface ExportOutcomeInput {
  readonly format: ExportFormat | 'pdf' | 'svg'
  readonly depth: number
  readonly profile: ColorProfileInfo | undefined
  readonly convertSrgb: boolean
  readonly embedProfile: boolean
  readonly options?: FormatOptions
}

export interface ExportOutcome {
  readonly bits: number
  readonly profile: string | null
  readonly convertedFrom: string | null
  readonly narrowed: boolean
}

export function exportOutcome(o: ExportOutcomeInput): ExportOutcome {
  const bits = exportBits(o.format, o.depth, o.options)
  const layered = o.format === 'psd' || o.format === 'psb'
  const source = o.profile?.tagged ? o.profile.name : null
  const convertedFrom = o.convertSrgb && !layered && o.profile && !o.profile.srgb ? o.profile.name : null
  const target = o.convertSrgb && !layered ? SRGB : source
  const embeds = o.format === 'pdf' || o.format === 'svg' || EMBEDS_ICC.has(o.format)
  return { bits, profile: o.embedProfile && embeds ? target : null, convertedFrom, narrowed: bits < o.depth }
}

export function outcomeText(o: ExportOutcome): string {
  const bits = `${o.bits} bit${o.bits === 1 ? '' : 's'} per channel${o.narrowed ? ` (the document has 16; the format holds ${o.bits})` : ''}`
  const color = o.convertedFrom ? `${o.convertedFrom} converted to sRGB` : null
  const profile = o.profile ? `${o.profile} embedded` : 'no color profile embedded'
  return [bits, color, profile].filter(Boolean).join(' · ')
}

export interface WrittenFormat {
  readonly bits_per_channel: number
  readonly channels: string
  readonly profile: string | null
  readonly converted_from: string | null
}

export function writtenText(w: WrittenFormat | undefined): string {
  if (!w) return ''
  const profile = w.profile ? `, ${w.profile}${w.converted_from ? ` converted from ${w.converted_from}` : ''}` : ', no color profile'
  return `${w.bits_per_channel}-bit ${w.channels}${profile}`
}
