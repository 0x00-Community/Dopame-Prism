export type DocToScreen = (x: number, y: number) => [number, number]
export type HandleDot = (x: number, y: number, r: number, fill: string) => void

export const GUIDE_STROKE = 'rgba(255,255,255,0.9)'

export function guideDash(dpr: number, dashed: boolean): number[] {
  return dashed ? [6 * dpr, 5 * dpr] : []
}

export function handleDot(ctx: CanvasRenderingContext2D, toScreen: DocToScreen, dpr: number): HandleDot {
  return (x, y, r, fill) => {
    const [sx, sy] = toScreen(x, y)
    ctx.fillStyle = fill
    ctx.beginPath()
    ctx.arc(sx, sy, r * dpr, 0, Math.PI * 2)
    ctx.fill()
    ctx.strokeStyle = 'rgba(0,0,0,0.7)'
    ctx.stroke()
  }
}

export function centrePin(dot: HandleDot, [x, y]: readonly [number, number]): void {
  dot(x, y, 7, 'rgba(255,255,255,0.95)')
  dot(x, y, 3, 'rgba(45,123,229,1)')
}
