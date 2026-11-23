import type { Rect } from './types.ts'

export interface Thumb {
  readonly width: number
  readonly height: number
  readonly data: Uint8ClampedArray
  readonly generation: number
}

export function unionRect(a: Rect, b: Rect): Rect {
  const x = Math.min(a.x, b.x)
  const y = Math.min(a.y, b.y)
  return { x, y, w: Math.max(a.x + a.w, b.x + b.w) - x, h: Math.max(a.y + a.h, b.y + b.h) - y }
}

export async function runLimited(jobs: readonly (() => Promise<void>)[], limit: number): Promise<void> {
  let next = 0
  const lanes = Array.from({ length: Math.min(limit, jobs.length) }, async () => {
    while (next < jobs.length) {
      const job = jobs[next++]!
      await job()
    }
  })
  await Promise.all(lanes)
}

// A thumbnail of `max` px on the long side from rows of `channels` bytes per pixel,
// each output pixel the mean of its box (grey input becomes grey RGBA).
export function boxThumb(src: Uint8Array, w: number, h: number, channels: 1 | 4, max: number): Thumb {
  const scale = Math.max(1, Math.max(w, h) / max)
  const tw = Math.max(1, Math.round(w / scale))
  const th = Math.max(1, Math.round(h / scale))
  const data = new Uint8ClampedArray(tw * th * 4)
  for (let ty = 0; ty < th; ty++) {
    const y0 = Math.floor((ty * h) / th)
    const y1 = Math.max(y0 + 1, Math.floor(((ty + 1) * h) / th))
    for (let tx = 0; tx < tw; tx++) {
      const x0 = Math.floor((tx * w) / tw)
      const x1 = Math.max(x0 + 1, Math.floor(((tx + 1) * w) / tw))
      const sum: [number, number, number, number] = [0, 0, 0, 0]
      for (let y = y0; y < y1; y++) {
        for (let x = x0; x < x1; x++) {
          const i = (y * w + x) * channels
          if (channels === 1) {
            sum[0] += src[i]!
          } else {
            const a = src[i + 3]!
            // over white, as Photoshop's channel thumbnails show transparent areas
            for (let c = 0; c < 3; c++) sum[c as 0 | 1 | 2] += (src[i + c]! * a + 255 * (255 - a)) / 255
          }
        }
      }
      const n = (y1 - y0) * (x1 - x0)
      const o = (ty * tw + tx) * 4
      if (channels === 1) data.set([sum[0] / n, sum[0] / n, sum[0] / n, 255], o)
      else data.set([sum[0] / n, sum[1] / n, sum[2] / n, 255], o)
    }
  }
  return { width: tw, height: th, data, generation: 0 }
}

// The first read of a mask or channel needs only what the worker stores: the rest is
// its default, which the display fills in (pages it has not loaded take the slot's fill).
// Later full refreshes (undo, a changed default) read everything.
export function firstRegion(known: number | undefined, stored: Rect | undefined, full: Rect): Rect {
  return known === undefined && stored ? stored : full
}
