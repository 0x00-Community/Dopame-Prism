import { perf } from './perf.ts'
import { pixelDiff } from '../model/pixelDiff.ts'
import type { Rect } from '../model/types.ts'

export class GoldenDiff {
  maxDiff = 0
  over1 = 0
  pixels = 0
  worst: { x: number; y: number; worker: number[]; gpu: number[] } | null = null

  add(worker: Uint8Array, gpu: Uint8Array, rect: Rect, bpp = 4): void {
    this.pixels += rect.w * rect.h
    const d = pixelDiff(worker, gpu, { width: rect.w, height: rect.h, channels: bpp })
    this.over1 += d.over
    if (d.max <= this.maxDiff) return
    this.maxDiff = d.max
    const at = d.maxAt * bpp
    this.worst = { x: rect.x + (d.maxAt % rect.w), y: rect.y + Math.floor(d.maxAt / rect.w), worker: [...worker.subarray(at, at + bpp)], gpu: [...gpu.subarray(at, at + bpp)] }
  }

  report(fields: Record<string, string>): void {
    perf.sample('golden:maxdiff', this.maxDiff)
    console.log(`[golden] ${JSON.stringify({ ...fields, pixels: this.pixels, maxDiff: this.maxDiff, over1: this.over1, worst: this.worst })}`)
  }
}
