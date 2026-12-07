import type { ColorProfileInfo } from './colorProfile.ts'
import type { CompatReport, ExportFormat } from './types.ts'

const SIXTEEN: ReadonlySet<string> = new Set(['png', 'tiff', 'pgm', 'ppm', 'pam', 'raw', 'psd', 'psb', 'svg'])
const EMBEDS_ICC: ReadonlySet<string> = new Set(['png', 'tiff', 'jpeg', 'psd', 'psb'])
const SRGB = 'sRGB IEC61966-2.1'
const NAMES: Readonly<Record<string, string>> = { jpeg: 'JPEG', gif: 'GIF', bmp: 'BMP', tga: 'Targa', pdf: 'the PDF (JPEG inside)', pbm: 'PBM' }
const NARROWED = '16 bits per channel saved as'

export const EXPORT_MAX_SIDE = 16384

export type OutcomeFormat = ExportFormat | 'pdf' | 'svg'

export interface FormatOptions {
  readonly tgaBits?: number
  readonly gray?: boolean
  readonly bitmap?: boolean
}

export function exportBits(format: OutcomeFormat, depth: number, options: FormatOptions = {}): number {
  if (format === 'pbm') return 1
  if ((format === 'psd' || format === 'psb') && options.bitmap) return 1
  if (format === 'tga' && options.tgaBits === 16 && !options.gray) return 5
  return SIXTEEN.has(format) ? depth : 8
}

export interface ExportOutcomeInput {
  readonly format: OutcomeFormat
  readonly depth: number
  readonly profile: ColorProfileInfo | undefined
  readonly convertSrgb: boolean
  readonly embedProfile: boolean
  readonly options?: FormatOptions
}

export interface ExportOutcome {
  readonly format: OutcomeFormat
  readonly bits: number
  readonly depth: number
  readonly profile: string | null
  readonly convertedFrom: string | null
  readonly narrowed: boolean
}

export function exportOutcome(o: ExportOutcomeInput): ExportOutcome {
  const bits = exportBits(o.format, o.depth, o.options)
  const layered = o.format === 'psd' || o.format === 'psb'
  const source = o.profile?.tagged ? o.profile.name : null
  const convertedFrom = o.convertSrgb && !layered && o.profile && !(o.profile.exact_srgb ?? o.profile.srgb) ? o.profile.name : null
  const target = o.convertSrgb && !layered ? SRGB : source
  const embeds = o.format === 'pdf' || o.format === 'svg' || EMBEDS_ICC.has(o.format)
  const narrowed = bits < o.depth && !o.options?.bitmap
  return { format: o.format, bits, depth: o.depth, profile: o.embedProfile && embeds ? target : null, convertedFrom, narrowed }
}

function bitsText(o: ExportOutcome): string {
  const per = o.bits === 1 ? '1 bit per pixel' : `${o.bits} bits per channel`
  if (o.format === 'svg') return `vector layers kept; other layers embedded as ${o.bits}-bit PNG images`
  return `${per}${o.narrowed ? ` (the document has ${o.depth}; the format holds ${o.bits})` : ''}`
}

export function outcomeText(o: ExportOutcome): string {
  const color = o.convertedFrom ? `${o.convertedFrom} converted to sRGB` : null
  const profile = o.profile ? `${o.profile} embedded` : 'no color profile embedded'
  return [bitsText(o), color, profile].filter(Boolean).join(' · ')
}

export interface BulkOutcome {
  readonly text: string
  readonly narrowed: boolean
}

export function bulkOutcome(format: OutcomeFormat, depths: readonly number[] | null, options: FormatOptions = {}): BulkOutcome {
  const bits = exportBits(format, 16, options)
  if (bits >= 16) return { text: '16-bit images keep 16 bits per channel', narrowed: false }
  const holds = `${NAMES[format] ?? format.toUpperCase()} holds ${bits}`
  if (!depths) return { text: `16-bit images are written at ${bits} bits per channel (${holds})`, narrowed: true }
  const deep = depths.filter((d) => d === 16).length
  if (deep === 0) return { text: `${bits} bits per channel`, narrowed: false }
  const which = depths.length === 1 ? 'The document is 16-bit and is' : `${deep} of ${depths.length} images ${deep === 1 ? 'is 16-bit and is' : 'are 16-bit and are'}`
  return { text: `${which} written at ${bits} bits per channel (${holds})`, narrowed: true }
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

export interface LoggedExport {
  readonly written?: WrittenFormat | undefined
  readonly export_report?: CompatReport | null | undefined
}

export function narrowing(report: CompatReport | null | undefined): string | null {
  return report?.degraded.find((line) => line.startsWith(NARROWED)) ?? null
}

export function exportLogLine(name: string, e: LoggedExport): string {
  const what = writtenText(e.written)
  const narrow = narrowing(e.export_report)
  return `[export] wrote ${name}${what ? `: ${what}` : ''}${narrow ? `; ${narrow}` : ''}`
}

export function narrowedNote(count: number): string {
  return count ? `; ${count} file${count === 1 ? '' : 's'} written at 8 bits per channel from 16-bit images` : ''
}

const exportHeight = (w: number, width: number, height: number): number => Math.max(1, Math.round((w * height) / Math.max(1, width)))

export function exportWidthLimit(width: number, height: number): number {
  let w = Math.max(1, Math.min(EXPORT_MAX_SIDE, Math.floor(((EXPORT_MAX_SIDE + 0.5) * width) / Math.max(1, height))))
  while (w > 1 && exportHeight(w, width, height) > EXPORT_MAX_SIDE) w--
  return w
}

export function scaleFits(width: number, height: number, percent: number): boolean {
  const w = Math.max(1, Math.round((width * percent) / 100))
  return w <= exportWidthLimit(width, height) && Math.max(1, Math.round((w * height) / width)) <= EXPORT_MAX_SIDE
}
