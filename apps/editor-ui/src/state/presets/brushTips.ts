import { store } from '../store.ts'

export interface BrushTip {
  readonly id: string
  readonly name: string
  readonly w: number
  readonly h: number
  readonly data: Uint8Array
}

export const MAX_TIP = 512

const KEY = 'dopame.brush.tips'

function encode(data: Uint8Array): string {
  let s = ''
  for (let i = 0; i < data.length; i += 0x8000) s += String.fromCharCode(...data.subarray(i, i + 0x8000))
  return btoa(s)
}

function decode(text: string): Uint8Array {
  const s = atob(text)
  const out = new Uint8Array(s.length)
  for (let i = 0; i < s.length; i++) out[i] = s.charCodeAt(i)
  return out
}

interface Stored {
  readonly id: string
  readonly name: string
  readonly w: number
  readonly h: number
  readonly data: string
}

export function loadBrushTips(): void {
  let tips: BrushTip[] = []
  try {
    const v: unknown = JSON.parse(globalThis.localStorage?.getItem(KEY) ?? '[]')
    if (Array.isArray(v)) {
      tips = v
        .filter((x): x is Stored => typeof x === 'object' && x !== null && typeof (x as Stored).id === 'string' && typeof (x as Stored).data === 'string')
        .map((x) => ({ id: x.id, name: x.name, w: x.w, h: x.h, data: decode(x.data) }))
        .filter((t) => t.data.length === t.w * t.h)
    }
  } catch {
    tips = []
  }
  store.set({ brushTips: tips })
}

export function saveBrushTips(tips: readonly BrushTip[]): boolean {
  try {
    globalThis.localStorage?.setItem(KEY, JSON.stringify(tips.map((t) => ({ id: t.id, name: t.name, w: t.w, h: t.h, data: encode(t.data) }))))
    return true
  } catch {
    return false
  }
}

export function tipOf(id: string | null): BrushTip | undefined {
  return id ? store.state.brushTips.find((t) => t.id === id) : undefined
}

export function coverageFrom(rgba: Uint8Array, w: number, h: number): { w: number; h: number; data: Uint8Array } | null {
  const cov = new Uint8Array(w * h)
  let x0 = w
  let y0 = h
  let x1 = -1
  let y1 = -1
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = (y * w + x) * 4
      const a = rgba[i + 3]! / 255
      const lum = 0.299 * rgba[i]! + 0.587 * rgba[i + 1]! + 0.114 * rgba[i + 2]!
      const c = Math.round(255 - (lum * a + 255 * (1 - a)))
      cov[y * w + x] = c
      if (c > 0) {
        x0 = Math.min(x0, x)
        y0 = Math.min(y0, y)
        x1 = Math.max(x1, x)
        y1 = Math.max(y1, y)
      }
    }
  }
  if (x1 < 0) return null
  const tw = x1 - x0 + 1
  const th = y1 - y0 + 1
  const scale = Math.min(1, MAX_TIP / Math.max(tw, th))
  const ow = Math.max(1, Math.round(tw * scale))
  const oh = Math.max(1, Math.round(th * scale))
  const out = new Uint8Array(ow * oh)
  for (let y = 0; y < oh; y++) {
    const sy0 = y0 + Math.floor(y / scale)
    const sy1 = Math.max(sy0 + 1, y0 + Math.floor((y + 1) / scale))
    for (let x = 0; x < ow; x++) {
      const sx0 = x0 + Math.floor(x / scale)
      const sx1 = Math.max(sx0 + 1, x0 + Math.floor((x + 1) / scale))
      let sum = 0
      let n = 0
      for (let sy = sy0; sy < Math.min(sy1, y1 + 1); sy++) {
        for (let sx = sx0; sx < Math.min(sx1, x1 + 1); sx++) {
          sum += cov[sy * w + sx]!
          n++
        }
      }
      out[y * ow + x] = n > 0 ? Math.round(sum / n) : 0
    }
  }
  return { w: ow, h: oh, data: out }
}
