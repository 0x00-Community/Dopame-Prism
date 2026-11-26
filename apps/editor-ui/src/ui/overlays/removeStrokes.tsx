import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef, useState } from 'react'
import { viewport } from '../../actions/index.ts'
import { clipHole, removeDilation, removeHole, strokeCloses, type Hole } from '../../paint/removeHole.ts'
import { useApp, useDoc } from '../../state/store.ts'

const STROKE = 'rgb(255, 48, 160)'
const FILL = 0xffa030ff

interface Painted {
  readonly version: number
  readonly generation: number
  readonly hole: Hole | null
  readonly image: HTMLCanvasElement | null
  readonly at: number
  readonly cost: number
}

function paintHole(hole: Hole): HTMLCanvasElement | null {
  const image = document.createElement('canvas')
  image.width = hole.w
  image.height = hole.h
  const ctx = image.getContext('2d')
  if (!ctx) return null
  const data = ctx.createImageData(hole.w, hole.h)
  const px = new Uint32Array(data.data.buffer)
  for (let i = 0; i < hole.mask.length; i++) {
    const a = hole.mask[i]!
    if (a) px[i] = a === 255 ? FILL : ((a << 24) | (FILL & 0xffffff)) >>> 0
  }
  ctx.putImageData(data, 0, 0)
  return image
}

export function RemoveStrokesOverlay() {
  const doc = useDoc()
  const draft = useApp((s) => s.removeDraft)
  const ref = useRef<HTMLCanvasElement>(null)
  const painted = useRef<Painted | null>(null)
  const [, setTick] = useState(0)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !draft) {
      painted.current = null
      return
    }
    const generation = doc.mask?.generation ?? -1
    const last = painted.current
    const now = performance.now()
    const stale = !last || last.version !== draft.version || last.generation !== generation
    let retry: ReturnType<typeof setTimeout> | null = null
    if (stale) {
      const wait = last && draft.live ? last.at + last.cost * 3 - now : 0
      if (wait <= 0) {
        const hole = removeHole(draft.strokes, doc.snapshot.width, doc.snapshot.height)
        const clipped = hole ? clipHole(hole, doc.mask) : null
        const image = clipped && clipped.area > 0 ? paintHole(clipped) : null
        painted.current = { version: draft.version, generation, hole: clipped, image, at: now, cost: performance.now() - now }
      } else {
        retry = setTimeout(() => setTick((t) => t + 1), wait)
      }
    }
    const dpr = viewport.dpr
    const w = Math.round(viewport.width * dpr)
    const h = Math.round(viewport.height * dpr)
    if (canvas.width !== w) canvas.width = w
    if (canvas.height !== h) canvas.height = h
    const cleanup = () => {
      if (retry) clearTimeout(retry)
    }
    const ctx = canvas.getContext('2d')
    if (!ctx) return cleanup
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.clearRect(0, 0, w, h)
    applyViewRotation(ctx, doc.view, w, h)
    const scale = doc.view.zoom * dpr
    ctx.translate(doc.view.panX, doc.view.panY)
    ctx.scale(scale, scale)
    const shown = painted.current
    if (shown?.hole && shown.image) {
      ctx.imageSmoothingEnabled = false
      ctx.drawImage(shown.image, shown.hole.x, shown.hole.y)
    }
    if (shown?.version !== draft.version && !doc.mask) {
      ctx.strokeStyle = STROKE
      ctx.fillStyle = STROKE
      ctx.lineCap = 'round'
      ctx.lineJoin = 'round'
      for (const stroke of draft.strokes) {
        const d = stroke.dabs
        if (d.length < 2) continue
        const r = Math.max(0.5, stroke.size / 2) + removeDilation(stroke.size)
        if (d.length === 2) {
          ctx.beginPath()
          ctx.arc(d[0]!, d[1]!, r, 0, Math.PI * 2)
          ctx.fill()
          continue
        }
        ctx.lineWidth = 2 * r
        ctx.beginPath()
        ctx.moveTo(d[0]!, d[1]!)
        for (let i = 2; i + 1 < d.length; i += 2) ctx.lineTo(d[i]!, d[i + 1]!)
        if (strokeCloses(stroke)) ctx.closePath()
        ctx.stroke()
      }
    }
    return cleanup
  })
  if (!doc || !draft) return null
  return <canvas ref={ref} className="transform-overlay remove-overlay" />
}
