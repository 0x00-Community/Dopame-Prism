import { type RefObject, useEffect } from 'react'
import { viewport } from '../../platform/viewport.ts'
import type { ViewGeometry } from '../../model/viewXf.ts'
import { beginOverlay, type OverlayFrame } from '../overlays/overlayFrame.ts'

export type BeginOverlay = (view?: ViewGeometry | null, dpr?: number) => OverlayFrame | null

export function useOverlayCanvas(ref: RefObject<HTMLCanvasElement | null>, draw: (begin: BeginOverlay, canvas: HTMLCanvasElement) => void): void {
  useEffect(() => {
    const canvas = ref.current
    if (!canvas) return
    draw((view, dpr = viewport.dpr) => beginOverlay(canvas, viewport, dpr, view), canvas)
  })
}
