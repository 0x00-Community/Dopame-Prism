export type TextWarpStyle =
  | 'none'
  | 'arc'
  | 'arcLower'
  | 'arcUpper'
  | 'arch'
  | 'bulge'
  | 'shellLower'
  | 'shellUpper'
  | 'flag'
  | 'wave'
  | 'fish'
  | 'rise'
  | 'fisheye'
  | 'inflate'
  | 'squeeze'
  | 'twist'

export interface TextWarp {
  readonly style: TextWarpStyle
  readonly bend: number
  readonly horizontal: number
  readonly vertical: number
  readonly orientation: 'horizontal' | 'vertical'
}

export const TEXT_WARP_STYLES: readonly { id: TextWarpStyle; label: string; group: number }[] = [
  { id: 'none', label: 'None', group: 0 },
  { id: 'arc', label: 'Arc', group: 1 },
  { id: 'arcLower', label: 'Arc Lower', group: 1 },
  { id: 'arcUpper', label: 'Arc Upper', group: 1 },
  { id: 'arch', label: 'Arch', group: 1 },
  { id: 'bulge', label: 'Bulge', group: 1 },
  { id: 'shellLower', label: 'Shell Lower', group: 1 },
  { id: 'shellUpper', label: 'Shell Upper', group: 1 },
  { id: 'flag', label: 'Flag', group: 2 },
  { id: 'wave', label: 'Wave', group: 2 },
  { id: 'fish', label: 'Fish', group: 2 },
  { id: 'rise', label: 'Rise', group: 2 },
  { id: 'fisheye', label: 'Fisheye', group: 3 },
  { id: 'inflate', label: 'Inflate', group: 3 },
  { id: 'squeeze', label: 'Squeeze', group: 3 },
  { id: 'twist', label: 'Twist', group: 3 },
]

export const NO_WARP: TextWarp = { style: 'none', bend: 0.5, horizontal: 0, vertical: 0, orientation: 'horizontal' }

function styled(style: TextWarpStyle, b: number, X: number, Y: number, w: number, h: number): [number, number] {
  const x = X / w
  const y = Y / h
  const s = y + 0.5
  const edge = 1 - 4 * x * x
  switch (style) {
    case 'arc': {
      const phi = Math.abs(b) * Math.PI
      if (phi < 1e-6) return [X, Y]
      const R = w / phi
      const up = b > 0 ? 1 : -1
      const r = R - up * Y
      const t = X / R
      return [r * Math.sin(t), up * (R - r * Math.cos(t))]
    }
    case 'arcLower':
      return [X, Y + b * 0.3 * w * edge * s]
    case 'arcUpper':
      return [X, Y - b * 0.3 * w * edge * (1 - s)]
    case 'arch':
      return [X, Y - b * 0.3 * w * edge]
    case 'bulge':
      return [X, Y + b * 0.5 * w * edge * y]
    case 'shellLower':
      return [X, Y + b * 0.3 * w * edge * (0.35 + 0.65 * s)]
    case 'shellUpper':
      return [X, Y - b * 0.3 * w * edge * (0.35 + 0.65 * (1 - s))]
    case 'flag':
      return [X, Y - b * 0.08 * w * Math.sin(2 * Math.PI * (x + 0.5))]
    case 'wave':
      return [X, Y * (1 + 0.5 * b * Math.cos(2 * Math.PI * (x + 0.5))) - b * 0.06 * w * Math.sin(2 * Math.PI * (x + 0.5))]
    case 'fish':
      return [X, Y * (1 + b * (1.2 * Math.sin(Math.PI * (x + 0.5)) - 0.6))]
    case 'rise':
      return [X, Y - b * 0.25 * w * Math.sin(Math.PI * x)]
    case 'fisheye': {
      const r = Math.hypot(2 * x, 2 * y)
      const k = 1 + b * 0.45 * Math.max(0, 1 - r * r)
      return [X * k, Y * k]
    }
    case 'inflate':
      return [X * (1 + b * 0.3 * (1 - 4 * y * y)), Y * (1 + b * 0.8 * edge)]
    case 'squeeze':
      return [X * (1 + b * 0.3 * (1 - 4 * y * y)), Y * (1 - b * 0.6 * edge)]
    case 'twist': {
      const r = Math.hypot(X, Y) / (w / 2)
      const t = b * Math.PI * 0.5 * Math.max(0, 1 - r)
      return [X * Math.cos(t) - Y * Math.sin(t), X * Math.sin(t) + Y * Math.cos(t)]
    }
    default:
      return [X, Y]
  }
}

export function warpMapper(w: TextWarp, width: number, height: number): (u: number, v: number) => [number, number] {
  const vertical = w.orientation === 'vertical'
  const W = Math.max(1, vertical ? height : width)
  const H = Math.max(1, vertical ? width : height)
  return (u, v) => {
    let X = (u - 0.5) * width
    let Y = (v - 0.5) * height
    if (vertical) [X, Y] = [Y, -X]
    let [nx, ny] = styled(w.style, w.bend, X, Y, W, H)
    nx = nx * (1 + w.vertical * (ny / H))
    ny = ny * (1 + w.horizontal * (nx / W))
    if (vertical) [nx, ny] = [-ny, nx]
    return [nx / width + 0.5, ny / height + 0.5]
  }
}

export function isWarped(w: TextWarp | undefined): w is TextWarp {
  return !!w && w.style !== 'none' && (w.bend !== 0 || w.horizontal !== 0 || w.vertical !== 0)
}

export function warpPixels(src: Uint8ClampedArray, sw: number, sh: number, map: (u: number, v: number) => [number, number], grid = 48) {
  const n = grid
  const vx = new Float64Array((n + 1) * (n + 1))
  const vy = new Float64Array((n + 1) * (n + 1))
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (let j = 0; j <= n; j++) {
    for (let i = 0; i <= n; i++) {
      const [u, v] = map(i / n, j / n)
      const k = j * (n + 1) + i
      vx[k] = u * sw
      vy[k] = v * sh
      x0 = Math.min(x0, vx[k]!)
      y0 = Math.min(y0, vy[k]!)
      x1 = Math.max(x1, vx[k]!)
      y1 = Math.max(y1, vy[k]!)
    }
  }
  const ox = Math.floor(x0)
  const oy = Math.floor(y0)
  const ow = Math.max(1, Math.ceil(x1) - ox)
  const oh = Math.max(1, Math.ceil(y1) - oy)
  const out = new Uint8ClampedArray(ow * oh * 4)
  const sample = (sx: number, sy: number, o: number) => {
    const fx = Math.min(sw - 1, Math.max(0, sx - 0.5))
    const fy = Math.min(sh - 1, Math.max(0, sy - 0.5))
    const ix = Math.floor(fx)
    const iy = Math.floor(fy)
    const ax = fx - ix
    const ay = fy - iy
    const ix1 = Math.min(sw - 1, ix + 1)
    const iy1 = Math.min(sh - 1, iy + 1)
    const a = (iy * sw + ix) * 4
    const b = (iy * sw + ix1) * 4
    const c = (iy1 * sw + ix) * 4
    const d = (iy1 * sw + ix1) * 4
    const wa = (1 - ax) * (1 - ay)
    const wb = ax * (1 - ay)
    const wc = (1 - ax) * ay
    const wd = ax * ay
    const alpha = src[a + 3]! * wa + src[b + 3]! * wb + src[c + 3]! * wc + src[d + 3]! * wd
    out[o + 3] = alpha
    if (alpha <= 0) return
    for (let ch = 0; ch < 3; ch++) {
      const p = src[a + ch]! * src[a + 3]! * wa + src[b + ch]! * src[b + 3]! * wb + src[c + ch]! * src[c + 3]! * wc + src[d + ch]! * src[d + 3]! * wd
      out[o + ch] = p / alpha
    }
  }
  const tri = (k0: number, k1: number, k2: number, s0: [number, number], s1: [number, number], s2: [number, number]) => {
    const ax = vx[k0]! - ox
    const ay = vy[k0]! - oy
    const bx = vx[k1]! - ox
    const by = vy[k1]! - oy
    const cx = vx[k2]! - ox
    const cy = vy[k2]! - oy
    const den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
    if (Math.abs(den) < 1e-12) return
    const minX = Math.max(0, Math.floor(Math.min(ax, bx, cx)))
    const maxX = Math.min(ow - 1, Math.ceil(Math.max(ax, bx, cx)))
    const minY = Math.max(0, Math.floor(Math.min(ay, by, cy)))
    const maxY = Math.min(oh - 1, Math.ceil(Math.max(ay, by, cy)))
    for (let py = minY; py <= maxY; py++) {
      const y = py + 0.5
      for (let px = minX; px <= maxX; px++) {
        const x = px + 0.5
        const l0 = ((by - cy) * (x - cx) + (cx - bx) * (y - cy)) / den
        const l1 = ((cy - ay) * (x - cx) + (ax - cx) * (y - cy)) / den
        const l2 = 1 - l0 - l1
        if (l0 < -1e-9 || l1 < -1e-9 || l2 < -1e-9) continue
        sample(l0 * s0[0] + l1 * s1[0] + l2 * s2[0], l0 * s0[1] + l1 * s1[1] + l2 * s2[1], (py * ow + px) * 4)
      }
    }
  }
  for (let j = 0; j < n; j++) {
    for (let i = 0; i < n; i++) {
      const k = j * (n + 1) + i
      const s00: [number, number] = [(i / n) * sw, (j / n) * sh]
      const s10: [number, number] = [((i + 1) / n) * sw, (j / n) * sh]
      const s01: [number, number] = [(i / n) * sw, ((j + 1) / n) * sh]
      const s11: [number, number] = [((i + 1) / n) * sw, ((j + 1) / n) * sh]
      tri(k, k + 1, k + n + 1, s00, s10, s01)
      tri(k + 1, k + n + 2, k + n + 1, s10, s11, s01)
    }
  }
  return { ox, oy, w: ow, h: oh, data: out }
}
