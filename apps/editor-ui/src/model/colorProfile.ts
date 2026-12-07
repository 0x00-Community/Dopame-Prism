export interface ColorCurve {
  readonly function?: number
  readonly params?: readonly number[]
  readonly table?: readonly number[]
}

export interface ColorProfileInfo {
  readonly name: string
  readonly hash: string
  readonly tagged: boolean
  readonly srgb: boolean
  readonly exact_srgb?: boolean
  readonly to_srgb: readonly number[]
  readonly curves: readonly ColorCurve[]
}

export interface ColorInfo {
  readonly transfer: string
  readonly alpha_mode: string
  readonly pixel_format: string
  readonly blend_space: string
  readonly profile?: ColorProfileInfo
}

export function bitDepth(color: ColorInfo | undefined): 8 | 16 {
  return color?.pixel_format === 'rgba16' ? 16 : 8
}

export const BUILTIN_PROFILES: ReadonlyArray<{ key: string; name: string }> = [
  { key: 'srgb', name: 'sRGB IEC61966-2.1' },
  { key: 'display-p3', name: 'Display P3' },
  { key: 'adobe-rgb', name: 'Adobe RGB (1998)' },
  { key: 'prophoto-rgb', name: 'ProPhoto RGB' },
]

export function profileLabel(key: string): string {
  if (key === 'none') return "Don't Color Manage"
  return BUILTIN_PROFILES.find((p) => p.key === key)?.name ?? key
}

export type ProfilePolicy = 'keep' | 'convert' | 'discard'

export interface ProfileProbe {
  readonly embedded: boolean
  readonly supported?: boolean
  readonly reason?: string
  readonly name?: string
  readonly srgb?: boolean
}

export interface ProfileReport {
  readonly embedded: string | null
  readonly action: 'none' | 'ignored' | 'discarded' | 'converted' | 'kept'
  readonly reason?: string
}

export function curveLinear(c: ColorCurve, encoded: number): number {
  const x = Math.min(1, Math.max(0, encoded))
  if (c.table && c.table.length > 0) {
    const pos = x * (c.table.length - 1)
    const i = Math.min(Math.floor(pos), c.table.length - 1)
    const j = Math.min(i + 1, c.table.length - 1)
    const f = pos - i
    return (c.table[i]! * (1 - f) + c.table[j]! * f) / 65535
  }
  const p = c.params ?? [1]
  const [g = 1, a = 1, b = 0, cc = 0, d = 0, e = 0, f = 0] = p
  const pw = (base: number) => (base > 0 ? Math.pow(base, g) : 0)
  switch (c.function ?? 0) {
    case 0:
      return pw(x)
    case 1:
      return pw(a * x + b)
    case 2:
      return pw(a * x + b) + cc
    case 3:
      return x >= d ? pw(a * x + b) : cc * x
    default:
      return x >= d ? pw(a * x + b) + e : cc * x + f
  }
}

export const DISPLAY_XF_BYTES = 4160

export type DisplaySpace = 'srgb' | 'display-p3'

export const PROOF_BYTES = 64

export type ProofSetup = 'cmyk' | 'internet' | 'mac' | 'protanopia' | 'deuteranopia'

export const PROOF_LABELS: Record<ProofSetup, string> = {
  cmyk: 'Working CMYK',
  internet: 'Internet Standard RGB (sRGB)',
  mac: 'Legacy Macintosh RGB (Gamma 1.8)',
  protanopia: 'Color Blindness – Protanopia-type',
  deuteranopia: 'Color Blindness – Deuteranopia-type',
}

const PROTANOPIA = [0.11238, 0.88762, 0.0, 0.11238, 0.88762, 0.0, 0.00401, -0.00401, 1.0]
const DEUTERANOPIA = [0.29275, 0.70725, 0.0, 0.29275, 0.70725, 0.0, -0.02234, 0.02234, 1.0]

export function proofData(setup: ProofSetup | null, lutSize = 0, warn = false): Float32Array<ArrayBuffer> {
  const data = new Float32Array(PROOF_BYTES / 4)
  const mode = new Uint32Array(data.buffer)
  mode[13] = lutSize
  mode[14] = warn && lutSize > 0 ? 1 : 0
  if (setup === 'cmyk' && lutSize > 0) mode[12] = 3
  if (setup === 'protanopia' || setup === 'deuteranopia') {
    const m = setup === 'protanopia' ? PROTANOPIA : DEUTERANOPIA
    data.set([m[0]!, m[1]!, m[2]!, 0, m[3]!, m[4]!, m[5]!, 0, m[6]!, m[7]!, m[8]!, 0], 0)
    mode[12] = 1
  } else if (setup === 'mac') {
    data[0] = 1.8 / 2.2
    mode[12] = 2
  }
  return data
}

const SRGB_TO_P3 = [0.8224621, 0.177538, 0.0, 0.0331941, 0.9668058, 0.0, 0.0170827, 0.0723974, 0.9105199]

export function displaySpaceFor(profile: ColorProfileInfo | null | undefined, wideOutput: boolean): DisplaySpace {
  return wideOutput && profile && profile.tagged && !profile.srgb ? 'display-p3' : 'srgb'
}

function multiply3(a: readonly number[], b: readonly number[]): number[] {
  const out: number[] = []
  for (let i = 0; i < 3; i++) for (let j = 0; j < 3; j++) out.push(a[i * 3]! * b[j]! + a[i * 3 + 1]! * b[3 + j]! + a[i * 3 + 2]! * b[6 + j]!)
  return out
}

export function displayTransformData(profile: ColorProfileInfo | null | undefined, space: DisplaySpace = 'srgb'): Float32Array<ArrayBuffer> {
  const data = new Float32Array(DISPLAY_XF_BYTES / 4)
  if (!profile || (profile.srgb && space === 'srgb') || profile.curves.length !== 3 || profile.to_srgb.length !== 9) return data
  const m = space === 'display-p3' ? multiply3(SRGB_TO_P3, profile.to_srgb) : profile.to_srgb
  data.set([m[0]!, m[1]!, m[2]!, 0, m[3]!, m[4]!, m[5]!, 0, m[6]!, m[7]!, m[8]!, 0], 0)
  new Uint32Array(data.buffer)[12] = 1
  for (let v = 0; v < 256; v++) {
    for (let c = 0; c < 3; c++) data[16 + v * 4 + c] = curveLinear(profile.curves[c]!, v / 255)
  }
  return data
}

export function profileMark(profile: ColorProfileInfo | null | undefined): string {
  if (!profile || !profile.tagged) return '#'
  return profile.srgb ? '' : '*'
}

export function profileKey(profile: ColorProfileInfo | null | undefined, space: DisplaySpace = 'srgb'): string {
  return profile && !profile.srgb ? `${profile.hash}:${space}` : ''
}
