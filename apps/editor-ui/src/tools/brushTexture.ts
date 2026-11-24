import type { Pattern } from '../core/patterns.ts'

export interface TextureSettings {
  readonly texturePattern: string | null
  readonly textureScale: number
  readonly textureDepth: number
  readonly textureInvert: boolean
  readonly textureBrightness: number
  readonly textureContrast: number
  readonly textureMode: 'multiply' | 'subtract'
  readonly textureEachTip: boolean
}

export interface BrushTextureData {
  readonly w: number
  readonly h: number
  readonly data: Uint8Array
  readonly scale: number
  readonly depth: number
  readonly subtract: boolean
  readonly eachTip: boolean
}

const cache = new Map<string, Uint8Array>()

export function textureBytes(pattern: Pattern, s: TextureSettings): Uint8Array {
  const key = `${pattern.id}:${pattern.w}x${pattern.h}:${s.textureInvert}:${s.textureBrightness}:${s.textureContrast}`
  const hit = cache.get(key)
  if (hit) return hit
  const out = new Uint8Array(pattern.w * pattern.h)
  const k = 1 + s.textureContrast / 100
  for (let i = 0; i < out.length; i++) {
    const r = pattern.rgba[i * 4]!
    const g = pattern.rgba[i * 4 + 1]!
    const b = pattern.rgba[i * 4 + 2]!
    let v = (30 * r + 59 * g + 11 * b) / 100
    v = (v - 128) * k + 128 + s.textureBrightness
    v = Math.min(255, Math.max(0, Math.round(v)))
    out[i] = s.textureInvert ? 255 - v : v
  }
  if (cache.size > 16) cache.clear()
  cache.set(key, out)
  return out
}

export function brushTexture(patterns: readonly Pattern[], s: TextureSettings & { readonly texture: boolean }): BrushTextureData | undefined {
  if (!s.texture || s.textureDepth <= 0) return undefined
  const pattern = patterns.find((p) => p.id === s.texturePattern) ?? patterns[0]
  if (!pattern || pattern.w > 4096 || pattern.h > 4096) return undefined
  return { w: pattern.w, h: pattern.h, data: textureBytes(pattern, s), scale: s.textureScale, depth: s.textureDepth, subtract: s.textureMode === 'subtract', eachTip: s.textureEachTip }
}
