export type LiquifyTool = 'warp' | 'reconstruct' | 'twirl' | 'pucker' | 'bloat'

export interface LiquifyBrush {
  readonly size: number
  readonly density: number
  readonly pressure: number
  readonly rate: number
}

export interface NodeBox {
  readonly i0: number
  readonly j0: number
  readonly i1: number
  readonly j1: number
}

export function falloff(t: number, density: number): number {
  if (t >= 1) return 0
  const soft = Math.min(1, Math.max(0, density / 100))
  const core = 1 - soft
  if (t <= core || soft === 0) return 1
  return 0.5 * (1 + Math.cos(Math.PI * ((t - core) / soft)))
}

export class LiquifyField {
  readonly gw: number
  readonly gh: number
  readonly cellX: number
  readonly cellY: number
  readonly d: Float32Array
  #scratch = new Float32Array(0)
  #box: NodeBox = { i0: 0, j0: 0, i1: -1, j1: -1 }

  constructor(
    readonly width: number,
    readonly height: number,
    readonly pw: number,
    readonly ph: number,
  ) {
    this.gw = pw + 1
    this.gh = ph + 1
    this.cellX = width / pw
    this.cellY = height / ph
    this.d = new Float32Array(this.gw * this.gh * 2)
  }

  get empty(): boolean {
    for (let k = 0; k < this.d.length; k++) if (Math.abs(this.d[k]!) > 1e-3) return false
    return true
  }

  get all(): NodeBox {
    return { i0: 0, j0: 0, i1: this.gw - 1, j1: this.gh - 1 }
  }

  snapshot(): Float32Array {
    return this.d.slice()
  }

  restore(from: Float32Array | null): void {
    if (from) this.d.set(from)
    else this.d.fill(0)
  }

  #node(i: number, j: number, c: number): number {
    const b = this.#box
    if (i >= b.i0 && i <= b.i1 && j >= b.j0 && j <= b.j1) return this.#scratch[((j - b.j0) * (b.i1 - b.i0 + 1) + (i - b.i0)) * 2 + c]!
    return this.d[(j * this.gw + i) * 2 + c]!
  }

  #sample(gx: number, gy: number, c: number): number {
    const x = Math.min(this.gw - 1, Math.max(0, gx))
    const y = Math.min(this.gh - 1, Math.max(0, gy))
    const i0 = Math.min(this.gw - 2, Math.floor(x))
    const j0 = Math.min(this.gh - 2, Math.floor(y))
    const tx = x - i0
    const ty = y - j0
    return (
      this.#node(i0, j0, c) * (1 - tx) * (1 - ty) +
      this.#node(i0 + 1, j0, c) * tx * (1 - ty) +
      this.#node(i0, j0 + 1, c) * (1 - tx) * ty +
      this.#node(i0 + 1, j0 + 1, c) * tx * ty
    )
  }

  #nodes(cx: number, cy: number, r: number): NodeBox | null {
    const i0 = Math.max(0, Math.floor((cx - r) / this.cellX))
    const i1 = Math.min(this.gw - 1, Math.ceil((cx + r) / this.cellX))
    const j0 = Math.max(0, Math.floor((cy - r) / this.cellY))
    const j1 = Math.min(this.gh - 1, Math.ceil((cy + r) / this.cellY))
    return i1 < i0 || j1 < j0 ? null : { i0, j0, i1, j1 }
  }

  #hold(box: NodeBox): void {
    const w = box.i1 - box.i0 + 1
    const need = w * (box.j1 - box.j0 + 1) * 2
    if (this.#scratch.length < need) this.#scratch = new Float32Array(need)
    for (let j = box.j0; j <= box.j1; j++) this.#scratch.set(this.d.subarray((j * this.gw + box.i0) * 2, (j * this.gw + box.i1 + 1) * 2), (j - box.j0) * w * 2)
    this.#box = box
  }

  #release(): void {
    this.#box = { i0: 0, j0: 0, i1: -1, j1: -1 }
  }

  #advect(cx: number, cy: number, brush: LiquifyBrush, motion: (x: number, y: number, w: number, out: Float64Array) => void): NodeBox | null {
    const r = brush.size / 2
    const box = this.#nodes(cx, cy, r)
    if (!box) return null
    this.#hold(box)
    const v = new Float64Array(2)
    const pressure = brush.pressure / 100
    for (let j = box.j0; j <= box.j1; j++) {
      const y = j * this.cellY
      for (let i = box.i0; i <= box.i1; i++) {
        const x = i * this.cellX
        const w = falloff(Math.hypot(x - cx, y - cy) / r, brush.density) * pressure
        if (w <= 0) continue
        motion(x - cx, y - cy, w, v)
        const gx = (x - v[0]!) / this.cellX
        const gy = (y - v[1]!) / this.cellY
        const k = (j * this.gw + i) * 2
        this.d[k] = this.#sample(gx, gy, 0) - v[0]!
        this.d[k + 1] = this.#sample(gx, gy, 1) - v[1]!
      }
    }
    this.#release()
    return box
  }

  warp(ax: number, ay: number, bx: number, by: number, brush: LiquifyBrush): NodeBox | null {
    const dist = Math.hypot(bx - ax, by - ay)
    if (dist === 0) return null
    const steps = Math.max(1, Math.ceil(dist / Math.max(1, brush.size / 8)))
    const sx = (bx - ax) / steps
    const sy = (by - ay) / steps
    let out: NodeBox | null = null
    for (let s = 0; s < steps; s++) {
      const box = this.#advect(ax + sx * s, ay + sy * s, brush, (_dx, _dy, w, v) => {
        v[0] = sx * w
        v[1] = sy * w
      })
      out = unite(out, box)
    }
    return out
  }

  twirl(cx: number, cy: number, brush: LiquifyBrush, clockwise: boolean): NodeBox | null {
    const angle = (clockwise ? 1 : -1) * 0.06 * (brush.rate / 100)
    return this.#advect(cx, cy, brush, (dx, dy, w, v) => {
      const a = angle * w
      const cos = Math.cos(a)
      const sin = Math.sin(a)
      v[0] = dx * cos - dy * sin - dx
      v[1] = dx * sin + dy * cos - dy
    })
  }

  scale(cx: number, cy: number, brush: LiquifyBrush, grow: boolean): NodeBox | null {
    const k = (grow ? 1 : -1) * 0.04 * (brush.rate / 100)
    return this.#advect(cx, cy, brush, (dx, dy, w, v) => {
      v[0] = dx * k * w
      v[1] = dy * k * w
    })
  }

  reconstruct(cx: number, cy: number, brush: LiquifyBrush): NodeBox | null {
    const r = brush.size / 2
    const box = this.#nodes(cx, cy, r)
    if (!box) return null
    const rate = 0.15 * (brush.rate / 100) * (brush.pressure / 100)
    for (let j = box.j0; j <= box.j1; j++) {
      const y = j * this.cellY
      for (let i = box.i0; i <= box.i1; i++) {
        const w = falloff(Math.hypot(i * this.cellX - cx, y - cy) / r, brush.density)
        if (w <= 0) continue
        const k = (j * this.gw + i) * 2
        const keep = 1 - rate * w
        this.d[k] = this.d[k]! * keep
        this.d[k + 1] = this.d[k + 1]! * keep
      }
    }
    return box
  }

  render(src: Uint8Array, out: Uint8ClampedArray, box: NodeBox): { x: number; y: number; w: number; h: number } {
    const { pw, ph, gw } = this
    const x0 = Math.max(0, box.i0 - 1)
    const x1 = Math.min(pw - 1, box.i1)
    const y0 = Math.max(0, box.j0 - 1)
    const y1 = Math.min(ph - 1, box.j1)
    const d = this.d
    const ix = 1 / this.cellX
    const iy = 1 / this.cellY
    for (let py = y0; py <= y1; py++) {
      for (let px = x0; px <= x1; px++) {
        const a = (py * gw + px) * 2
        const b = a + gw * 2
        const dx = 0.25 * (d[a]! + d[a + 2]! + d[b]! + d[b + 2]!)
        const dy = 0.25 * (d[a + 1]! + d[a + 3]! + d[b + 1]! + d[b + 3]!)
        const o = (py * pw + px) * 4
        if (Math.abs(dx) < 1e-4 && Math.abs(dy) < 1e-4) {
          out[o] = src[o]!
          out[o + 1] = src[o + 1]!
          out[o + 2] = src[o + 2]!
          out[o + 3] = src[o + 3]!
          continue
        }
        sampleInto(src, pw, ph, px + dx * ix, py + dy * iy, out, o)
      }
    }
    return { x: x0, y: y0, w: x1 - x0 + 1, h: y1 - y0 + 1 }
  }
}

export function renderMesh(f: LiquifyField, out: Uint8ClampedArray, box: NodeBox, spacing: number): { x: number; y: number; w: number; h: number } {
  const { pw, ph, gw, d } = f
  const x0 = Math.max(0, box.i0 - 2)
  const x1 = Math.min(pw - 1, box.i1)
  const y0 = Math.max(0, box.j0 - 2)
  const y1 = Math.min(ph - 1, box.j1)
  const cell = (px: number, py: number, c: number) => {
    const a = (py * gw + px) * 2 + c
    const b = a + gw * 2
    const shift = 0.25 * (d[a]! + d[a + 2]! + d[b]! + d[b + 2]!)
    return Math.floor(((c === 0 ? (px + 0.5) * f.cellX : (py + 0.5) * f.cellY) + shift) / spacing)
  }
  for (let py = y0; py <= y1; py++) {
    for (let px = x0; px <= x1; px++) {
      const cx = cell(px, py, 0)
      const cy = cell(px, py, 1)
      const right = px + 1 < pw && (cell(px + 1, py, 0) !== cx || cell(px + 1, py, 1) !== cy)
      const below = py + 1 < ph && (cell(px, py + 1, 0) !== cx || cell(px, py + 1, 1) !== cy)
      const line = right || below
      const o = (py * pw + px) * 4
      out[o] = out[o + 1] = out[o + 2] = 110
      out[o + 3] = line ? 220 : 0
    }
  }
  return { x: x0, y: y0, w: x1 - x0 + 1, h: y1 - y0 + 1 }
}

function unite(a: NodeBox | null, b: NodeBox | null): NodeBox | null {
  if (!a) return b
  if (!b) return a
  return { i0: Math.min(a.i0, b.i0), j0: Math.min(a.j0, b.j0), i1: Math.max(a.i1, b.i1), j1: Math.max(a.j1, b.j1) }
}

function sampleInto(src: Uint8Array, w: number, h: number, fx: number, fy: number, out: Uint8ClampedArray, o: number): void {
  const x0 = Math.floor(fx)
  const y0 = Math.floor(fy)
  const tx = fx - x0
  const ty = fy - y0
  let r = 0
  let g = 0
  let b = 0
  let a = 0
  for (let k = 0; k < 4; k++) {
    const x = x0 + (k & 1)
    const y = y0 + (k >> 1)
    if (x < 0 || y < 0 || x >= w || y >= h) continue
    const p = (y * w + x) * 4
    const wt = (k & 1 ? tx : 1 - tx) * (k >> 1 ? ty : 1 - ty) * src[p + 3]!
    r += src[p]! * wt
    g += src[p + 1]! * wt
    b += src[p + 2]! * wt
    a += wt
  }
  if (a <= 1e-6) {
    out[o] = out[o + 1] = out[o + 2] = out[o + 3] = 0
    return
  }
  out[o] = r / a
  out[o + 1] = g / a
  out[o + 2] = b / a
  out[o + 3] = a
}
