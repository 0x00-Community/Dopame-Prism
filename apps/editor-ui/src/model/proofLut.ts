export type ProofIntent = 'perceptual' | 'relative' | 'saturation' | 'absolute'
export type ProofSimulate = 'none' | 'ink' | 'paper'

export const PROOF_INTENTS: Record<ProofIntent, string> = {
  perceptual: 'Perceptual',
  relative: 'Relative Colorimetric',
  saturation: 'Saturation',
  absolute: 'Absolute Colorimetric',
}

export interface CmykProof {
  readonly profile: string | null
  readonly name: string
  readonly intent: ProofIntent
  readonly bpc: boolean
  readonly simulate: ProofSimulate
  readonly custom: boolean
}

export const DEFAULT_CMYK_PROOF: CmykProof = { profile: null, name: 'Working CMYK', intent: 'relative', bpc: true, simulate: 'none', custom: false }

export interface ProofProfile {
  readonly name: string
  readonly path: string
  readonly synthetic: boolean
}

export interface ProofLut {
  readonly size: number
  readonly nodes: Float32Array<ArrayBuffer>
  readonly outOfGamut: number
}

export const LUT_SIZE = 33

export const GAMUT_GREY = 128

export function proofKey(proof: CmykProof, display: string, profileHash: string): string {
  return [proof.profile ?? '', proof.intent, proof.bpc ? 1 : 0, proof.simulate, display, profileHash].join('|')
}

export function lutFromWire(bytes: Uint8Array, size: number, outOfGamut = 0): ProofLut {
  const count = size * size * size * 4
  if (bytes.byteLength < count * 2) throw new Error(`proof lut has ${bytes.byteLength} bytes, expected ${count * 2}`)
  const view = new DataView(bytes.buffer, bytes.byteOffset, count * 2)
  const nodes = new Float32Array(count)
  for (let i = 0; i < count; i++) nodes[i] = view.getUint16(i * 2, true) / 65535
  return { size, nodes, outOfGamut }
}

export function sampleProofLut(lut: ProofLut, r: number, g: number, b: number): [number, number, number, number] {
  const n = lut.size
  const s = n - 1
  const x = Math.min(1, Math.max(0, r)) * s
  const y = Math.min(1, Math.max(0, g)) * s
  const z = Math.min(1, Math.max(0, b)) * s
  const x0 = Math.min(Math.floor(x), n - 2)
  const y0 = Math.min(Math.floor(y), n - 2)
  const z0 = Math.min(Math.floor(z), n - 2)
  const fx = x - x0
  const fy = y - y0
  const fz = z - z0
  const d = lut.nodes
  const at = (dx: number, dy: number, dz: number) => (((z0 + dz) * n + (y0 + dy)) * n + (x0 + dx)) * 4
  const i000 = at(0, 0, 0)
  const i111 = at(1, 1, 1)
  if (fx >= fy && fy >= fz) return blend(d, i000, at(1, 0, 0), at(1, 1, 0), i111, fx, fy, fz)
  if (fx >= fz && fz >= fy) return blend(d, i000, at(1, 0, 0), at(1, 0, 1), i111, fx, fz, fy)
  if (fz >= fx && fx >= fy) return blend(d, i000, at(0, 0, 1), at(1, 0, 1), i111, fz, fx, fy)
  if (fy >= fx && fx >= fz) return blend(d, i000, at(0, 1, 0), at(1, 1, 0), i111, fy, fx, fz)
  if (fy >= fz && fz >= fx) return blend(d, i000, at(0, 1, 0), at(0, 1, 1), i111, fy, fz, fx)
  return blend(d, i000, at(0, 0, 1), at(0, 1, 1), i111, fz, fy, fx)
}

function blend(d: Float32Array, p0: number, p1: number, p2: number, p3: number, w1: number, w2: number, w3: number): [number, number, number, number] {
  const out: [number, number, number, number] = [0, 0, 0, 0]
  for (let c = 0; c < 4; c++) {
    const v0 = d[p0 + c]!
    const v1 = d[p1 + c]!
    const v2 = d[p2 + c]!
    const v3 = d[p3 + c]!
    out[c] = v0 + (v1 - v0) * w1 + (v2 - v1) * w2 + (v3 - v2) * w3
  }
  return out
}

export function proofPixels(rgba: Uint8ClampedArray, lut: ProofLut, warn: boolean, display: Uint8ClampedArray | null = null): void {
  for (let i = 0; i < rgba.length; i += 4) {
    const o = sampleProofLut(lut, rgba[i]! / 255, rgba[i + 1]! / 255, rgba[i + 2]! / 255)
    if (warn && o[3] >= 0.5) {
      rgba[i] = GAMUT_GREY
      rgba[i + 1] = GAMUT_GREY
      rgba[i + 2] = GAMUT_GREY
      continue
    }
    if (display) {
      rgba[i] = display[i]!
      rgba[i + 1] = display[i + 1]!
      rgba[i + 2] = display[i + 2]!
      continue
    }
    rgba[i] = Math.round(Math.min(1, Math.max(0, o[0])) * 255)
    rgba[i + 1] = Math.round(Math.min(1, Math.max(0, o[1])) * 255)
    rgba[i + 2] = Math.round(Math.min(1, Math.max(0, o[2])) * 255)
  }
}
