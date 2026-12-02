import type { ViewState } from '../../model/display.ts'
import type { Rect, StrokeStyle } from '../../model/types.ts'
import { intersects, type Box } from './damage.ts'

const STROKE_TIMEOUT_MS = 5000

interface PendingStroke {
  readonly style: StrokeStyle
  readonly dabs: readonly number[]
  readonly rect: Rect
  readonly ended: number
  awaiting: number
}

interface StrokeHost {
  readonly width: number
  readonly height: number
  damage(rect: Rect): void
  refreshed(rect: Rect, awaiting: number): boolean
  onLoaded(): void
}

export class StrokePreview {
  readonly #host: StrokeHost
  #stroke: { style: StrokeStyle; dabs: number[] } | null = null
  #pending: PendingStroke[] = []
  #strokeShown = 0
  #retry: ReturnType<typeof setTimeout> | null = null

  constructor(host: StrokeHost) {
    this.#host = host
  }

  get stroking(): boolean {
    return this.#stroke !== null
  }

  begin(style: StrokeStyle): void {
    this.#stroke = { style, dabs: [] }
    this.#strokeShown = 0
  }

  recolor(color: readonly [number, number, number]): void {
    if (!this.#stroke) return
    this.#stroke = { ...this.#stroke, style: { ...this.#stroke.style, color } }
    this.#damageDabs(this.#stroke.style, this.#stroke.dabs, 0)
  }

  add(dabs: readonly number[]): void {
    this.#stroke?.dabs.push(...dabs)
  }

  end(): Promise<Rect | null> {
    const stroke = this.#stroke
    this.#stroke = null
    if (!stroke || stroke.dabs.length === 0) return Promise.resolve(null)
    if (stroke.dabs.length > this.#strokeShown) this.#damageDabs(stroke.style, stroke.dabs, this.#strokeShown)
    const r = Math.max(stroke.style.size / 2, 0.5)
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = 0; i < stroke.dabs.length; i += 2) {
      x0 = Math.min(x0, stroke.dabs[i]! - r)
      y0 = Math.min(y0, stroke.dabs[i + 1]! - r)
      x1 = Math.max(x1, stroke.dabs[i]! + r)
      y1 = Math.max(y1, stroke.dabs[i + 1]! + r)
    }
    const rx = Math.max(0, Math.floor(x0))
    const ry = Math.max(0, Math.floor(y0))
    const rect = { x: rx, y: ry, w: Math.min(this.#host.width, Math.ceil(x1)) - rx, h: Math.min(this.#host.height, Math.ceil(y1)) - ry }
    if (rect.w <= 0 || rect.h <= 0) return Promise.resolve(null)
    this.#pending.push({ style: stroke.style, dabs: stroke.dabs, rect, ended: performance.now(), awaiting: Infinity })
    return Promise.resolve(rect)
  }

  stale(rect: Rect, epoch: number): void {
    for (const p of this.#pending) if (p.awaiting === Infinity && intersects(rect, p.rect)) p.awaiting = epoch
  }

  advance(): void {
    this.#prune()
    if (this.#stroke && this.#stroke.dabs.length > this.#strokeShown) {
      this.#damageDabs(this.#stroke.style, this.#stroke.dabs, this.#strokeShown)
      this.#strokeShown = this.#stroke.dabs.length
    }
  }

  destroy(): void {
    if (this.#retry) clearTimeout(this.#retry)
    this.#retry = null
    this.#pending = []
  }

  #damageDabs(style: StrokeStyle, dabs: readonly number[], from: number): void {
    const r = Math.max(style.size / 2, 0.5) + 1
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = from - (from % 2); i < dabs.length; i += 2) {
      x0 = Math.min(x0, dabs[i]!)
      y0 = Math.min(y0, dabs[i + 1]!)
      x1 = Math.max(x1, dabs[i]!)
      y1 = Math.max(y1, dabs[i + 1]!)
    }
    if (x1 >= x0) this.#host.damage({ x: x0 - r, y: y0 - r, w: x1 - x0 + 2 * r, h: y1 - y0 + 2 * r })
  }

  #prune(): void {
    const now = performance.now()
    const keep: PendingStroke[] = []
    for (const p of this.#pending) {
      if (now - p.ended < STROKE_TIMEOUT_MS && !(p.awaiting !== Infinity && this.#host.refreshed(p.rect, p.awaiting))) keep.push(p)
      else this.#damageDabs(p.style, p.dabs, 0)
    }
    this.#pending = keep
    if (this.#pending.length > 0 && !this.#retry) {
      this.#retry = setTimeout(() => {
        this.#retry = null
        this.#host.onLoaded()
      }, 100)
    }
  }

  draw(ctx: CanvasRenderingContext2D, view: ViewState, within: Box | null): void {
    const strokes = [...this.#pending.map((p) => ({ style: p.style, dabs: p.dabs })), ...(this.#stroke ? [this.#stroke] : [])]
    const s = view.zoom * view.dpr
    for (const { style, dabs } of strokes) {
      if (dabs.length === 0) continue
      const r = Math.max((style.size / 2) * s, 0.5)
      const pad = r / s + 1
      const [cr, cg, cb] = style.target === 'mask' ? [128, 128, 128] : style.tool === 'eraser' ? [255, 255, 255] : style.color
      ctx.globalAlpha = Math.min(1, style.opacity * (style.tool === 'eraser' ? 0.6 : 1))
      ctx.fillStyle = `rgb(${cr}, ${cg}, ${cb})`
      ctx.beginPath()
      for (let i = 0; i < dabs.length; i += 2) {
        if (within && (dabs[i]! < within.x0 - pad || dabs[i]! > within.x1 + pad || dabs[i + 1]! < within.y0 - pad || dabs[i + 1]! > within.y1 + pad)) continue
        const x = view.panX + dabs[i]! * s
        const y = view.panY + dabs[i + 1]! * s
        ctx.moveTo(x + r, y)
        ctx.arc(x, y, r, 0, Math.PI * 2)
      }
      ctx.fill()
      ctx.globalAlpha = 1
    }
  }
}
