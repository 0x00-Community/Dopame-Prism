import { perf } from './perf.ts'
import type { Rect } from '../model/types.ts'

export class GoldenDiff {
  maxDiff = 0
  over1 = 0
  pixels = 0
  worst: { x: number; y: number; worker: number[]; gpu: number[] } | null = null

  add(worker: Uint8Array, gpu: Uint8Array, rect: Rect, bpp = 4): void {
    this.pixels += rect.w * rect.h
    for (let i = 0; i < worker.length; i++) {
      const d = Math.abs(worker[i]! - gpu[i]!)
      if (d > 1) this.over1++
      if (d <= this.maxDiff) continue
      this.maxDiff = d
      const p = Math.floor(i / bpp)
      const at = p * bpp
      const x = rect.x + (p % rect.w)
      const y = rect.y + Math.floor(p / rect.w)
      this.worst = { x, y, worker: [...worker.subarray(at, at + bpp)], gpu: [...gpu.subarray(at, at + bpp)] }
    }
  }

  report(fields: Record<string, string>): void {
    perf.sample('golden:maxdiff', this.maxDiff)
    console.log(`[golden] ${JSON.stringify({ ...fields, pixels: this.pixels, maxDiff: this.maxDiff, over1: this.over1, worst: this.worst })}`)
  }
}
