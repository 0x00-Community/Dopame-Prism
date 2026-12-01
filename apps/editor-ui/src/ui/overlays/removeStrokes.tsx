import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef, useState } from 'react'
import { viewport } from '../../actions/index.ts'
import { clipHoleSteps, holeStep, removeDilation, removeHoleSteps, strokeCloses, type Hole, type HoleClip, type HoleStroke } from '../../paint/removeHole.ts'
import { runSliced, type SliceRun, type SliceSteps as Steps } from '../../platform/slices.ts'
import { useApp, useDoc } from '../../state/store.ts'

const STROKE = 'rgb(255, 48, 160)'
const FILL = 0xffa030ff

interface Painted {
  readonly version: number
  readonly generation: number
  readonly step: number
  readonly hole: Hole | null
  readonly image: HTMLCanvasElement | null
}

interface Job {
  readonly version: number
  readonly generation: number
  readonly step: number
  run: SliceRun | null
}

const BAND = 1 << 18

interface Surface {
  readonly canvas: HTMLCanvasElement
  pixels: Uint32Array
}

function sameRows(a: Uint32Array, b: Uint32Array, from: number, to: number): boolean {
  for (let i = from; i < to; i++) if (a[i] !== b[i]) return false
  return true
}

function* paintHole(hole: Hole, step: number, surface: Surface): Steps<HTMLCanvasElement | null> {
  const w = Math.ceil(hole.w / step)
  const h = Math.ceil(hole.h / step)
  const rows = Math.max(1, Math.floor(BAND / (hole.w * step)))
  const sum = new Uint32Array(w)
  const area = step * step
  const px = new Uint32Array(w * h)
  for (let y0 = 0; y0 < h; y0 += rows) {
    const n = Math.min(rows, h - y0)
    for (let r = y0; r < y0 + n; r++) {
      sum.fill(0)
      const top = r * step
      for (let y = top; y < Math.min(hole.h, top + step); y++) {
        const base = y * hole.w
        for (let x = 0; x < hole.w; x++) sum[(x / step) | 0]! += hole.mask[base + x]!
      }
      for (let x = 0; x < w; x++) {
        const a = Math.round(sum[x]! / area)
        if (a) px[r * w + x] = a === 255 ? FILL : ((a << 24) | (FILL & 0xffffff)) >>> 0
      }
    }
    yield
  }
  const canvas = surface.canvas
  const ctx = canvas.getContext('2d')
  if (!ctx) return null
  const resized = canvas.width !== w || canvas.height !== h
  if (resized) {
    canvas.width = w
    canvas.height = h
  }
  const before = resized ? new Uint32Array(w * h) : surface.pixels
  const bytes = new Uint8ClampedArray(px.buffer)
  for (let y0 = 0; y0 < h; y0 += rows) {
    const n = Math.min(rows, h - y0)
    if (sameRows(px, before, y0 * w, (y0 + n) * w)) continue
    ctx.putImageData(new ImageData(bytes.slice(y0 * w * 4, (y0 + n) * w * 4), w, n), 0, y0)
  }
  surface.pixels = px
  return canvas
}

function* holeImage(
  strokes: readonly HoleStroke[],
  width: number,
  height: number,
  selection: HoleClip | null,
  step: number,
  surface: Surface,
): Steps<{ hole: Hole | null; image: HTMLCanvasElement | null }> {
  const hole = yield* removeHoleSteps(strokes, width, height)
  const clipped = hole ? yield* clipHoleSteps(hole, selection) : null
  const image = clipped && clipped.area > 0 ? yield* paintHole(clipped, step, surface) : null
  return { hole: clipped, image }
}

function* repaint(hole: Hole | null, step: number, surface: Surface): Steps<{ hole: Hole | null; image: HTMLCanvasElement | null }> {
  const image = hole && hole.area > 0 ? yield* paintHole(hole, step, surface) : null
  return { hole, image }
}

export function RemoveStrokesOverlay() {
  const doc = useDoc()
  const draft = useApp((s) => s.removeDraft)
  const ref = useRef<HTMLCanvasElement>(null)
  const painted = useRef<Painted | null>(null)
  const job = useRef<Job | null>(null)
  const surface = useRef<Surface | null>(null)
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
    const step = holeStep(doc.view.zoom, viewport.dpr)
    const same = (p: Job | Painted | null) => p !== null && p.version === draft.version && p.generation === generation
    const current = (p: Job | Painted | null) => same(p) && p!.step === step
    const running = job.current
    if (running && !current(running) && (!draft.live || running.generation !== generation)) {
      running.run?.cancel()
      job.current = null
    }
    const last = painted.current
    if (!current(last) && !job.current) {
      const entry: Job = { version: draft.version, generation, step, run: null }
      surface.current ??= { canvas: document.createElement('canvas'), pixels: new Uint32Array(0) }
      const steps = same(last)
        ? repaint(last!.hole, step, surface.current)
        : holeImage(
            draft.strokes.map((s) => ({ size: s.size, dabs: s.dabs.slice() })),
            doc.snapshot.width,
            doc.snapshot.height,
            doc.mask,
            step,
            surface.current,
          )
      job.current = entry
      entry.run = runSliced(steps, (out) => {
        if (job.current === entry) job.current = null
        painted.current = { version: entry.version, generation: entry.generation, step: entry.step, ...out }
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
      ctx.imageSmoothingEnabled = shown.step > 1
      ctx.drawImage(shown.image, shown.hole.x, shown.hole.y, shown.image.width * shown.step, shown.image.height * shown.step)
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
