import { applyViewRotation } from '../core/viewXf.ts'
import { useEffect, useRef } from 'react'
import { sampleMask, viewport } from '../core/actions.ts'
import { useApp, useDoc } from '../core/store.ts'

export function ContentAwareFillOverlay() {
  const doc = useDoc()
  const ca = useApp((s) => s.caFill)
  const ref = useRef<HTMLCanvasElement>(null)
  const tint = useRef<{ canvas: HTMLCanvasElement; version: number; sampling: string } | null>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !ca) return
    const { width, height } = doc.snapshot
    let t = tint.current
    if (!t || t.version !== ca.version || t.sampling !== ca.sampling || t.canvas.width !== width || t.canvas.height !== height) {
      const off = t?.canvas ?? document.createElement('canvas')
      off.width = width
      off.height = height
      const octx = off.getContext('2d')!
      const img = octx.createImageData(width, height)
      const mask = sampleMask(doc, ca)
      for (let i = 0; i < mask.length; i++) {
        if (!mask[i]) continue
        img.data[i * 4 + 1] = 200
        img.data[i * 4 + 3] = 110
      }
      octx.putImageData(img, 0, 0)
      t = tint.current = { canvas: off, version: ca.version, sampling: ca.sampling }
    }
    const dpr = viewport.dpr
    const w = Math.round(viewport.width * dpr)
    const h = Math.round(viewport.height * dpr)
    if (canvas.width !== w) canvas.width = w
    if (canvas.height !== h) canvas.height = h
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.clearRect(0, 0, w, h)
    applyViewRotation(ctx, doc.view, w, h)
    const scale = doc.view.zoom * dpr
    ctx.imageSmoothingEnabled = false
    ctx.drawImage(t.canvas, doc.view.panX, doc.view.panY, width * scale, height * scale)
  })
  if (!doc || !ca) return null
  return <canvas ref={ref} className="transform-overlay" />
}
