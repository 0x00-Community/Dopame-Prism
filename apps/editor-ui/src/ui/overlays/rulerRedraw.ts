export interface RulerDrawn {
  readonly canvas: object | null
  readonly key: string
}

export interface RulerView {
  readonly zoom: number
  readonly panX: number
  readonly panY: number
}

export const NOTHING_DRAWN: RulerDrawn = { canvas: null, key: '' }

export function rulerKeys(width: number, height: number, view: RulerView, dpr: number, mirror: number | null, theme: string): { top: string; left: string } {
  return {
    top: `${width}|${view.zoom}|${view.panX}|${dpr}|${mirror}|${theme}`,
    left: `${height}|${view.zoom}|${view.panY}|${dpr}|${theme}`,
  }
}

export function rulerStale(drawn: RulerDrawn, canvas: object | null, key: string): boolean {
  return canvas !== null && (canvas !== drawn.canvas || key !== drawn.key)
}
