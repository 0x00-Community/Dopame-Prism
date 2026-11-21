export class DabPath {
  readonly spacing: number
  readonly all: number[] = []
  #lastX = 0
  #lastY = 0
  #started = false
  #carry = 0

  constructor(size: number, spacingRatio = 0.25) {
    this.spacing = Math.max(1, size * spacingRatio)
  }

  get last(): { x: number; y: number } | null {
    return this.#started ? { x: this.#lastX, y: this.#lastY } : null
  }

  add(x: number, y: number): number[] {
    const out: number[] = []
    if (!this.#started) {
      this.#started = true
      this.#lastX = x
      this.#lastY = y
      this.#carry = 0
      out.push(x, y)
      this.all.push(x, y)
      return out
    }
    const dx = x - this.#lastX
    const dy = y - this.#lastY
    const length = Math.hypot(dx, dy)
    if (length === 0) return out
    let travelled = this.spacing - this.#carry
    while (travelled <= length) {
      const t = travelled / length
      const px = this.#lastX + dx * t
      const py = this.#lastY + dy * t
      out.push(px, py)
      this.all.push(px, py)
      travelled += this.spacing
    }
    this.#carry = length - (travelled - this.spacing)
    this.#lastX = x
    this.#lastY = y
    return out
  }
}
