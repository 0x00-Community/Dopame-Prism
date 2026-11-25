export const CANVAS_MAX_AREA = 1 << 28

const CANDIDATES = [16384, 8192] as const
const FALLBACK = 4096

let side: number | null = null

function readsBack(w: number, h: number): boolean {
  const canvas = document.createElement('canvas')
  canvas.width = w
  canvas.height = h
  try {
    const ctx = canvas.getContext('2d', { willReadFrequently: true })
    if (!ctx) return false
    ctx.fillStyle = '#ffffff'
    ctx.fillRect(w - 1, h - 1, 1, 1)
    return ctx.getImageData(w - 1, h - 1, 1, 1).data[3] === 255
  } catch {
    return false
  } finally {
    canvas.width = 0
    canvas.height = 0
  }
}

export function canvasMaxSide(): number {
  if (side === null) side = CANDIDATES.find((n) => readsBack(n, 1) && readsBack(1, n)) ?? FALLBACK
  return side
}

export function canvasFits(w: number, h: number): boolean {
  const max = canvasMaxSide()
  return w > 0 && h > 0 && w <= max && h <= max && w * h <= CANVAS_MAX_AREA
}
