import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef, useState } from 'react'
import { viewport } from '../../actions/index.ts'
import { clipHoleSteps, removeDilation, removeHoleSteps, strokeCloses, type Hole, type HoleClip, type HoleStroke, type Steps } from '../../paint/removeHole.ts'
import { runSliced, type SliceRun } from '../../platform/slices.ts'
import { useApp, useDoc } from '../../state/store.ts'

const STROKE = 'rgb(255, 48, 160)'
const FILL = 0xffa030ff

interface Painted {
  readonly version: number
  readonly generation: number
  readonly hole: Hole | null
  readonly image: HTMLCanvasElement | null
}

interface Job {
  readonly version: number
  readonly generation: number
  run: SliceRun | null
}

const BAND = 1 << 18

function* paintHole(hole: Hole): Steps<HTMLCanvasElement | null> {
  const image = document.createElement('canvas')
  image.width = hole.w
  image.height = hole.h
  const ctx = image.getContext('2d')
  if (!ctx) return null
  const rows = Math.max(1, Math.floor(BAND / hole.w))
  for (let y0 = 0; y0 < hole.h; y0 += rows) {
    const n = Math.min(rows, hole.h - y0)
    const data = ctx.createImageData(hole.w, n)
    const px = new Uint32Array(data.data.buffer)
    const base = y0 * hole.w
    for (let i = 0; i < n * hole.w; i++) {
      const a = hole.mask[base + i]!
      if (a) px[i] = a === 255 ? FILL : ((a << 24) | (FILL & 0xffffff)) >>> 0
    }
    ctx.putImageData(data, 0, y0)
    yield
  }
  return image
}

function* holeImage(strokes: readonly HoleStroke[], width: number, height: number, selection: HoleClip | null): Steps<{ hole: Hole | null; image: HTMLCanvasElement | null }> {
  const hole = yield* removeHoleSteps(strokes, width, height)
  const clipped = hole ? yield* clipHoleSteps(hole, selection) : null
  const image = clipped && clipped.area > 0 ? yield* paintHole(clipped) : null
  return { hole: clipped, image }
}

export function RemoveStrokesOverlay() {
  const doc = useDoc()
  const draft = useApp((s) => s.removeDraft)
  const ref = useRef<HTMLCanvasElement>(null)
  const painted = useRef<Painted | null>(null)
  const job = useRef<Job | null>(null)
  const [, setTick] = useState(0)
  useEffect(
    () => () => {
      job.current?.run?.cancel()
      job.current = null
    },
    [],
  )
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !draft) {
      painted.current = null
      job.current?.run?.cancel()
      job.current = null
      return
    }
    const generation = doc.mask?.generation ?? -1
    const current = (p: { version: number; generation: number } | null) => p !== null && p.version === draft.version && p.generation === generation
    const running = job.current
    if (running && !current(running) && (!draft.live || running.generation !== generation)) {
      running.run?.cancel()
      job.current = null
    }
    if (!current(painted.current) && !job.current) {
      const strokes = draft.strokes.map((s) => ({ size: s.size, dabs: s.dabs.slice() }))
      const entry: Job = { version: draft.version, generation, run: null }
      job.current = entry
      entry.run = runSliced(holeImage(strokes, doc.snapshot.width, doc.snapshot.height, doc.mask), (out) => {
        if (job.current === entry) job.current = null
        painted.current = { version: entry.version, generation: entry.generation, ...out }
        setTick((t) => t + 1)
      })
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
  })
  if (!doc || !draft) return null
  return <canvas ref={ref} className="transform-overlay remove-overlay" />
}
