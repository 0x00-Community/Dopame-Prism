export interface Pin {
  readonly sx: number
  readonly sy: number
  readonly x: number
  readonly y: number
}

export function mlsRigid(from: ReadonlyArray<readonly [number, number]>, to: ReadonlyArray<readonly [number, number]>, vx: number, vy: number): [number, number] {
  const n = from.length
  if (n === 0) return [vx, vy]
  if (n === 1) return [vx + to[0]![0] - from[0]![0], vy + to[0]![1] - from[0]![1]]
  let wsum = 0
  let px = 0
  let py = 0
  let qx = 0
  let qy = 0
  const w = new Float64Array(n)
  for (let i = 0; i < n; i++) {
    const dx = from[i]![0] - vx
    const dy = from[i]![1] - vy
    const d2 = dx * dx + dy * dy
    if (d2 < 1e-9) return [to[i]![0], to[i]![1]]
    w[i] = 1 / d2
    wsum += w[i]!
    px += w[i]! * from[i]![0]
    py += w[i]! * from[i]![1]
    qx += w[i]! * to[i]![0]
    qy += w[i]! * to[i]![1]
  }
  px /= wsum
  py /= wsum
  qx /= wsum
  qy /= wsum
  let a = 0
  let b = 0
  for (let i = 0; i < n; i++) {
    const hx = from[i]![0] - px
    const hy = from[i]![1] - py
    const kx = to[i]![0] - qx
    const ky = to[i]![1] - qy
    a += w[i]! * (hx * kx + hy * ky)
    b += w[i]! * (hx * ky - hy * kx)
  }
  const len = Math.hypot(a, b)
  if (len < 1e-12) return [vx - px + qx, vy - py + qy]
  const c = a / len
  const s = b / len
  const rx = vx - px
  const ry = vy - py
  return [c * rx - s * ry + qx, s * rx + c * ry + qy]
}

export interface PuppetField {
  readonly gw: number
  readonly gh: number
  readonly d: Float32Array
}

export function puppetField(pins: readonly Pin[], width: number, height: number, maxNodes = 257): PuppetField {
  const cell = Math.max(width, height) / (maxNodes - 1)
  const gw = Math.max(2, Math.min(maxNodes, Math.ceil(width / cell) + 1))
  const gh = Math.max(2, Math.min(maxNodes, Math.ceil(height / cell) + 1))
  const d = new Float32Array(gw * gh * 2)
  const from = pins.map((p) => [p.x, p.y] as const)
  const to = pins.map((p) => [p.sx, p.sy] as const)
  for (let j = 0; j < gh; j++) {
    const y = (j * height) / (gh - 1)
    for (let i = 0; i < gw; i++) {
      const x = (i * width) / (gw - 1)
      const [sx, sy] = mlsRigid(from, to, x, y)
      const k = (j * gw + i) * 2
      d[k] = sx - x
      d[k + 1] = sy - y
    }
  }
  return { gw, gh, d }
}

export function forwardPoint(pins: readonly Pin[], x: number, y: number): [number, number] {
  return mlsRigid(
    pins.map((p) => [p.sx, p.sy] as const),
    pins.map((p) => [p.x, p.y] as const),
    x,
    y,
  )
}

export function sourcePoint(pins: readonly Pin[], x: number, y: number): [number, number] {
  return mlsRigid(
    pins.map((p) => [p.x, p.y] as const),
    pins.map((p) => [p.sx, p.sy] as const),
    x,
    y,
  )
}
