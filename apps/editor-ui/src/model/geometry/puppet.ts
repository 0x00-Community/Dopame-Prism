export interface Pin {
  readonly sx: number
  readonly sy: number
  readonly x: number
  readonly y: number
  readonly angle?: number
}

export type PuppetMode = 'rigid' | 'normal' | 'distort'
export type PuppetDensity = 'fewer' | 'normal' | 'more'

export interface PuppetSettings {
  readonly mode: PuppetMode
  readonly density: PuppetDensity
  readonly expansion: number
}

export const PUPPET_DEFAULTS: PuppetSettings = { mode: 'normal', density: 'normal', expansion: 2 }

export const PUPPET_MODES: readonly { id: PuppetMode; label: string }[] = [
  { id: 'rigid', label: 'Rigid' },
  { id: 'normal', label: 'Normal' },
  { id: 'distort', label: 'Distort' },
]

export const PUPPET_DENSITIES: readonly { id: PuppetDensity; label: string }[] = [
  { id: 'fewer', label: 'Fewer Points' },
  { id: 'normal', label: 'Normal' },
  { id: 'more', label: 'More Points' },
]

export interface Handle {
  readonly fx: number
  readonly fy: number
  readonly tx: number
  readonly ty: number
}

export function mlsMap(mode: PuppetMode, handles: readonly Handle[], weights: ArrayLike<number>, vx: number, vy: number): [number, number] {
  const n = handles.length
  if (n === 0) return [vx, vy]
  let wsum = 0
  let px = 0
  let py = 0
  let qx = 0
  let qy = 0
  for (let i = 0; i < n; i++) {
    const w = weights[i]!
    if (!Number.isFinite(w)) return [handles[i]!.tx + vx - handles[i]!.fx, handles[i]!.ty + vy - handles[i]!.fy]
    const h = handles[i]!
    wsum += w
    px += w * h.fx
    py += w * h.fy
    qx += w * h.tx
    qy += w * h.ty
  }
  px /= wsum
  py /= wsum
  qx /= wsum
  qy /= wsum
  const rx = vx - px
  const ry = vy - py
  if (n === 1) return [rx + qx, ry + qy]
  if (mode === 'distort') {
    let a = 0
    let b = 0
    let d = 0
    let m00 = 0
    let m01 = 0
    let m10 = 0
    let m11 = 0
    for (let i = 0; i < n; i++) {
      const w = weights[i]!
      const hx = handles[i]!.fx - px
      const hy = handles[i]!.fy - py
      const kx = handles[i]!.tx - qx
      const ky = handles[i]!.ty - qy
      a += w * hx * hx
      b += w * hx * hy
      d += w * hy * hy
      m00 += w * hx * kx
      m01 += w * hx * ky
      m10 += w * hy * kx
      m11 += w * hy * ky
    }
    const det = a * d - b * b
    if (Math.abs(det) > 1e-9 * Math.max(1, a * d)) {
      const ix = (d * rx - b * ry) / det
      const iy = (-b * rx + a * ry) / det
      return [ix * m00 + iy * m10 + qx, ix * m01 + iy * m11 + qy]
    }
  }
  let c = 0
  let s = 0
  let mu = 0
  for (let i = 0; i < n; i++) {
    const w = weights[i]!
    const hx = handles[i]!.fx - px
    const hy = handles[i]!.fy - py
    const kx = handles[i]!.tx - qx
    const ky = handles[i]!.ty - qy
    c += w * (hx * kx + hy * ky)
    s += w * (hx * ky - hy * kx)
    mu += w * (hx * hx + hy * hy)
  }
  const len = Math.hypot(c, s)
  if (len < 1e-12) return [rx + qx, ry + qy]
  const scale = mode === 'normal' && mu > 1e-12 ? len / mu : 1
  const cc = (c / len) * scale
  const ss = (s / len) * scale
  return [cc * rx - ss * ry + qx, ss * rx + cc * ry + qy]
}

export function pinHandles(pins: readonly Pin[], radius: number): { handles: Handle[]; owner: number[] } {
  const handles: Handle[] = []
  const owner: number[] = []
  pins.forEach((p, i) => {
    handles.push({ fx: p.sx, fy: p.sy, tx: p.x, ty: p.y })
    owner.push(i)
    if (p.angle === undefined) return
    const c = Math.cos(p.angle)
    const s = Math.sin(p.angle)
    for (const [ox, oy] of [[radius, 0], [-radius, 0], [0, radius], [0, -radius]] as const) {
      handles.push({ fx: p.sx + ox, fy: p.sy + oy, tx: p.x + c * ox - s * oy, ty: p.y + s * ox + c * oy })
      owner.push(i)
    }
  })
  return { handles, owner }
}
