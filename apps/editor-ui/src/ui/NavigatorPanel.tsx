import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { useDoc } from '../core/store.ts'
import { Panel, Slider } from './widgets.tsx'

const BOX_W = 220
const BOX_H = 150
const MAX_LEVEL = 4

// Photoshop's Navigator: the image as a thumbnail with the visible area outlined in
// red; drag the box (or click) to scroll, the slider zooms.
export function NavigatorPanel() {
  const doc = useDoc()
  const canvasRef = useRef<HTMLCanvasElement>(null)
  const [thumb, setThumb] = useState<{ bitmap: HTMLCanvasElement; w: number; h: number } | null>(null)
  const [view, setView] = useState({ zoom: 1, panX: 0, panY: 0, vw: 1, vh: 1 })
  const version = doc?.version ?? 0

  // The composite at the coarsest level that still covers the box, re-read after edits.
  useEffect(() => {
    if (!doc) return
    let cancelled = false
    const timer = setTimeout(async () => {
      const { width, height } = doc.snapshot
      const fit = Math.min(BOX_W / width, BOX_H / height, 1)
      const level = Math.min(MAX_LEVEL, Math.max(0, Math.floor(Math.log2(1 / fit))))
      const lw = Math.ceil(width / 2 ** level)
      const lh = Math.ceil(height / 2 ** level)
      const rgba = await doc.readComposite({ x: 0, y: 0, w: lw, h: lh }, level)
      if (cancelled || rgba.length < lw * lh * 4) return
      const bitmap = document.createElement('canvas')
      bitmap.width = lw
      bitmap.height = lh
      bitmap.getContext('2d')?.putImageData(new ImageData(new Uint8ClampedArray(rgba.subarray(0, lw * lh * 4)), lw, lh), 0, 0)
      setThumb({ bitmap, w: Math.max(1, Math.round(width * fit)), h: Math.max(1, Math.round(height * fit)) })
    }, 300)
    return () => {
      cancelled = true
      clearTimeout(timer)
    }
  }, [doc, version])

  // The view moves without a document change, so follow it.
  useEffect(() => {
    if (!doc) return
    const id = setInterval(() => {
      const v = doc.view
      const next = { zoom: v.zoom, panX: v.panX, panY: v.panY, vw: actions.viewport.width, vh: actions.viewport.height }
      setView((old) => (old.zoom === next.zoom && old.panX === next.panX && old.panY === next.panY && old.vw === next.vw && old.vh === next.vh ? old : next))
    }, 100)
    return () => clearInterval(id)
  }, [doc])

  const scale = doc && thumb ? thumb.w / doc.snapshot.width : 1
  const dpr = actions.viewport.dpr
  const box = doc
    ? {
        x: (-view.panX / (view.zoom * dpr)) * scale,
        y: (-view.panY / (view.zoom * dpr)) * scale,
        w: (view.vw / view.zoom) * scale,
        h: (view.vh / view.zoom) * scale,
      }
    : null

  useEffect(() => {
    const canvas = canvasRef.current
    if (!canvas || !thumb || !box) return
    canvas.width = Math.round(BOX_W * dpr)
    canvas.height = Math.round(BOX_H * dpr)
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
    ctx.fillStyle = '#1e1e1e'
    ctx.fillRect(0, 0, BOX_W, BOX_H)
    const ox = (BOX_W - thumb.w) / 2
    const oy = (BOX_H - thumb.h) / 2
    ctx.imageSmoothingEnabled = true
    ctx.drawImage(thumb.bitmap, ox, oy, thumb.w, thumb.h)
    ctx.strokeStyle = '#ff2b2b'
    ctx.lineWidth = 1.5
    ctx.strokeRect(ox + box.x, oy + box.y, box.w, box.h)
  })

  if (!doc) return <Panel id="navigator" tabs={['Navigator']} pages={[<div key="none" className="empty">No document</div>]} />
  // Centre the view on the thumbnail point under the pointer.
  const scrollTo = (e: React.PointerEvent<HTMLCanvasElement>) => {
    if (!thumb) return
    const r = e.currentTarget.getBoundingClientRect()
    const ox = (BOX_W - thumb.w) / 2
    const oy = (BOX_H - thumb.h) / 2
    const cx = (e.clientX - r.left - ox) / scale
    const cy = (e.clientY - r.top - oy) / scale
    doc.view.panX = (actions.viewport.width / 2 - cx * doc.view.zoom) * dpr
    doc.view.panY = (actions.viewport.height / 2 - cy * doc.view.zoom) * dpr
    doc.changed()
    actions.viewport.invalidate()
  }
  const percent = Math.round(view.zoom * 1000) / 10
  const tick = Math.round(Math.log2(view.zoom / 0.01) * 100)
  const page = (
    <div className="navigator">
      <canvas
        ref={canvasRef}
        className="navigator-thumb"
        style={{ width: BOX_W, height: BOX_H }}
        onPointerDown={(e) => {
          e.currentTarget.setPointerCapture(e.pointerId)
          scrollTo(e)
        }}
        onPointerMove={(e) => {
          if (e.buttons & 1) scrollTo(e)
        }}
      />
      <div className="navigator-zoom">
        <span className="mono">{percent}%</span>
        <Slider value={tick} min={0} max={Math.round(Math.log2(32 / 0.01) * 100)} format={() => ''} onChange={(t) => actions.zoomTo(0.01 * 2 ** (t / 100) * 100)} width={150} />
      </div>
    </div>
  )
  return <Panel id="navigator" tabs={['Navigator']} pages={[page]} />
}
