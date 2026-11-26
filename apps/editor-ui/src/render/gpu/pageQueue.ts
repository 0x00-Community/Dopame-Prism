export interface PageFocus {
  readonly x: number
  readonly y: number
  readonly level: number
}

export interface QueuedPage {
  readonly level: number
  readonly tx: number
  readonly ty: number
}

export function pageDistance(page: QueuedPage, focus: PageFocus, tile: number): number {
  const n = tile * 2 ** page.level
  return Math.hypot((page.tx + 0.5) * n - focus.x, (page.ty + 0.5) * n - focus.y)
}

export function pickNext(queue: readonly QueuedPage[], focus: PageFocus | null, tile: number): number {
  if (!focus || queue.length < 2) return queue.length ? 0 : -1
  let best = 0
  let bestCoarse = false
  let bestDistance = Infinity
  queue.forEach((page, i) => {
    const coarse = page.level > focus.level
    const d = pageDistance(page, focus, tile)
    if ((coarse && !bestCoarse) || (coarse === bestCoarse && d < bestDistance)) {
      best = i
      bestCoarse = coarse
      bestDistance = d
    }
  })
  return best
}

export class UploadMeter {
  readonly #cap: number
  #window = -1
  #spent = 0

  constructor(cap: number) {
    this.#cap = cap
  }

  admit(bytes: number, frame: number): boolean {
    if (frame !== this.#window) {
      this.#window = frame
      this.#spent = 0
    }
    if (this.#spent > 0 && this.#spent + bytes > this.#cap) return false
    this.#spent += bytes
    return true
  }
}
