export interface Region {
  readonly level: number
  readonly x: number
  readonly y: number
  readonly w: number
  readonly h: number
}

const REGION_MARGIN = 0.25
const REGION_SHRINK = 3

export function nextRegion(level: number, lw: number, lh: number, x0: number, y0: number, x1: number, y1: number, current: Region | null): Region | null {
  const mx = Math.ceil((x1 - x0) * REGION_MARGIN) + 64
  const my = Math.ceil((y1 - y0) * REGION_MARGIN) + 64
  const x = Math.max(0, x0 - mx)
  const y = Math.max(0, y0 - my)
  const next = { level, x, y, w: Math.min(lw, x1 + mx) - x, h: Math.min(lh, y1 + my) - y }
  const r = current
  const inside = r && r.level === level && x0 >= r.x && y0 >= r.y && x1 <= r.x + r.w && y1 <= r.y + r.h
  return inside && r.w * r.h <= REGION_SHRINK * next.w * next.h ? null : next
}
