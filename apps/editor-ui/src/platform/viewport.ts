export interface ViewportPort {
  readonly width: number
  readonly height: number
  readonly dpr: number
  invalidate(): void
}

let port: ViewportPort = { width: 1, height: 1, dpr: 1, invalidate: () => {} }

export function setViewport(next: ViewportPort): void {
  port = next
}

export function viewportPort(): ViewportPort {
  return port
}

export const viewport: ViewportPort = {
  get width() {
    return port.width
  },
  get height() {
    return port.height
  },
  get dpr() {
    return port.dpr
  },
  invalidate: () => port.invalidate(),
}
