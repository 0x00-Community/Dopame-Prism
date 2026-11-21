import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { perf } from '../core/perf.ts'
import type { DocumentSession } from '../core/session.ts'
import { store, useApp, useDoc, type ToolId } from '../core/store.ts'
import type { Rect } from '../core/types.ts'
import { DabPath } from '../tools/dabs.ts'
import { HANDLES, handlePoint, inside, scaleBy, centre } from '../tools/affine.ts'
import { Rulers } from './Rulers.tsx'
import { TransformOverlay } from './TransformOverlay.tsx'
import { Icon } from './widgets.tsx'

interface Gesture {
  move(e: PointerEvent): void
  up(e: PointerEvent): void
}

const CURSORS: Record<ToolId, string> = {
  move: 'move',
  marquee: 'crosshair',
  eyedropper: 'crosshair',
  brush: 'none',
  eraser: 'none',
  bucket: 'crosshair',
  gradient: 'crosshair',
  hand: 'grab',
  zoom: 'zoom-in',
}

function toDoc(doc: DocumentSession, canvas: HTMLCanvasElement, e: { clientX: number; clientY: number }): { x: number; y: number; cssX: number; cssY: number } {
  const box = canvas.getBoundingClientRect()
  const cssX = e.clientX - box.left
  const cssY = e.clientY - box.top
  const dpr = actions.viewport.dpr
  return { x: (cssX * dpr - doc.view.panX) / (doc.view.zoom * dpr), y: (cssY * dpr - doc.view.panY) / (doc.view.zoom * dpr), cssX, cssY }
}

function samplesOf(e: PointerEvent): PointerEvent[] {
  const coalesced = typeof e.getCoalescedEvents === 'function' ? e.getCoalescedEvents() : []
  return coalesced.length > 0 ? coalesced : [e]
}

class InputMeter {
  #events = 0
  #samples = 0
  #since = performance.now()
  #lastSample = 0

  record(samples: readonly PointerEvent[]): void {
    this.#events++
    this.#samples += samples.length
    for (const s of samples) {
      if (this.#lastSample > 0 && s.timeStamp > this.#lastSample) perf.sample('input:gap', s.timeStamp - this.#lastSample)
      this.#lastSample = s.timeStamp
    }
  }

  flush(label: string): void {
    const seconds = (performance.now() - this.#since) / 1000
    if (this.#events > 0) {
      const gap = perf.summary('input:gap')
      console.log(
        `[input] ${JSON.stringify({ label, events: this.#events, samples: this.#samples, seconds: +seconds.toFixed(3), eventsPerSec: +(this.#events / seconds).toFixed(1), samplesPerEvent: +(this.#samples / this.#events).toFixed(2), gapP50: gap?.p50, gapMax: gap?.max })}`,
      )
    }
    this.#events = 0
    this.#samples = 0
    this.#since = performance.now()
    this.#lastSample = 0
  }
}

export function Viewport() {
  const doc = useDoc()
  const docs = useApp((s) => s.docs)
  const tool = useApp((s) => s.tool)
  const status = useApp((s) => s.status)
  const rulers = useApp((s) => s.rulers)
  const canvasRef = useRef<HTMLCanvasElement>(null)
  const wrapRef = useRef<HTMLDivElement>(null)
  const gesture = useRef<Gesture | null>(null)
  const cursor = useRef<{ x: number; y: number } | null>(null)
  const guide = useRef<{ x0: number; y0: number; x1: number; y1: number } | null>(null)
  const spaceDown = useRef(false)
  const [docPoint, setDocPoint] = useState<{ x: number; y: number } | null>(null)
  const meter = useRef(new InputMeter())

  useEffect(() => {
    const canvas = canvasRef.current
    const wrap = wrapRef.current
    if (!canvas || !wrap) return
    let raf = 0
    let needs = true
    const resize = () => {
      const box = wrap.getBoundingClientRect()
      const dpr = window.devicePixelRatio || 1
      actions.viewport.width = Math.max(1, box.width)
      actions.viewport.height = Math.max(1, box.height)
      actions.viewport.dpr = dpr
      const w = Math.max(1, Math.round(box.width * dpr))
      const h = Math.max(1, Math.round(box.height * dpr))
      const d = store.doc
      if (d && !d.fitted) actions.fit(d)
      if (canvas.width !== w || canvas.height !== h) {
        canvas.width = w
        canvas.height = h
        invalidate()
      }
    }
    const tick = (time: number) => {
      raf = 0
      const d = store.doc
      if (!d) return
      const t0 = performance.now()
      d.gpu.attach(canvas)
      const settings = store.state.tool === 'eraser' ? store.state.eraser : store.state.brush
      const brushy = store.state.tool === 'brush' || store.state.tool === 'eraser'
      const c = cursor.current
      d.gpu.frame({
        zoom: d.view.zoom,
        panX: d.view.panX,
        panY: d.view.panY,
        dpr: actions.viewport.dpr,
        selection: d.selection,
        cursor: brushy && c && !spaceDown.current ? { x: c.x * actions.viewport.dpr, y: c.y * actions.viewport.dpr, radius: settings.size / 2 } : null,
        line: guide.current,
        time: time / 1000,
      })
      perf.sample('frame:cpu', performance.now() - t0)
      if (d.selection) {
        setTimeout(() => {
          if (!raf) raf = requestAnimationFrame(tick)
        }, 100)
      }
      if (needs) needs = false
    }
    const invalidate = () => {
      needs = true
      if (!raf) raf = requestAnimationFrame(tick)
    }
    actions.viewport.invalidate = invalidate
    resize()
    invalidate()
    window.addEventListener('resize', resize)
    const timer = setInterval(resize, 500)
    return () => {
      window.removeEventListener('resize', resize)
      clearInterval(timer)
      if (raf) cancelAnimationFrame(raf)
    }
  }, [])

  useEffect(() => {
    actions.viewport.invalidate()
  }, [doc, doc?.version])

  useEffect(() => {
    const down = (e: KeyboardEvent) => {
      if (e.code === 'Space' && !(e.target instanceof HTMLInputElement)) {
        spaceDown.current = true
        actions.viewport.invalidate()
      }
    }
    const up = (e: KeyboardEvent) => {
      if (e.code === 'Space') {
        spaceDown.current = false
        actions.viewport.invalidate()
      }
    }
    window.addEventListener('keydown', down)
    window.addEventListener('keyup', up)
    return () => {
      window.removeEventListener('keydown', down)
      window.removeEventListener('keyup', up)
    }
  }, [])

  const begin = (e: PointerEvent, d: DocumentSession, canvas: HTMLCanvasElement): Gesture | null => {
    const active = spaceDown.current ? 'hand' : store.state.tool
    const start = toDoc(d, canvas, e)
    if (active === 'hand' || e.button === 1) {
      let lx = e.clientX
      let ly = e.clientY
      return {
        move: (ev) => {
          actions.panBy(ev.clientX - lx, ev.clientY - ly)
          lx = ev.clientX
          ly = ev.clientY
        },
        up: () => undefined,
      }
    }
    const transform = store.state.transform
    if (transform) {
      const zoom = d.view.zoom
      const handle = HANDLES.find((h) => {
        const [hx, hy] = handlePoint(transform, h)
        return Math.hypot((hx - start.x) * zoom, (hy - start.y) * zoom) <= 8
      })
      if (handle) {
        return {
          move: (ev) => {
            const p = toDoc(d, canvas, ev)
            actions.updateTransform(scaleBy(transform, handle, p.x, p.y, ev.shiftKey))
          },
          up: () => undefined,
        }
      }
      if (inside(transform, start.x, start.y)) {
        return {
          move: (ev) => {
            const p = toDoc(d, canvas, ev)
            actions.updateTransform({ ...transform, tx: transform.tx + p.x - start.x, ty: transform.ty + p.y - start.y })
          },
          up: () => undefined,
        }
      }
      const [cx, cy] = centre(transform)
      const pivotX = cx + transform.tx
      const pivotY = cy + transform.ty
      const a0 = Math.atan2(start.y - pivotY, start.x - pivotX)
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          let angle = transform.angle + Math.atan2(p.y - pivotY, p.x - pivotX) - a0
          if (ev.shiftKey) angle = Math.round(angle / (Math.PI / 12)) * (Math.PI / 12)
          actions.updateTransform({ ...transform, angle })
        },
        up: () => undefined,
      }
    }
    if (active === 'zoom') {
      actions.zoomAt(e.altKey ? 0.5 : 2, start.cssX, start.cssY)
      return null
    }
    if (active === 'eyedropper') {
      const pick = (p: { x: number; y: number }) => {
        const x = Math.floor(p.x)
        const y = Math.floor(p.y)
        if (x < 0 || y < 0 || x >= d.snapshot.width || y >= d.snapshot.height) return
        void d.gpu.readPixels('composite', { x, y, w: 1, h: 1 }).then((px) => store.set({ fg: [px[0]!, px[1]!, px[2]!] }))
      }
      pick(start)
      return { move: (ev) => pick(toDoc(d, canvas, ev)), up: () => undefined }
    }
    if (active === 'marquee') {
      const sx = Math.round(start.x)
      const sy = Math.round(start.y)
      let moved = false
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          let ex = Math.round(p.x)
          let ey = Math.round(p.y)
          if (ev.shiftKey) {
            const side = Math.max(Math.abs(ex - sx), Math.abs(ey - sy))
            ex = sx + Math.sign(ex - sx || 1) * side
            ey = sy + Math.sign(ey - sy || 1) * side
          }
          const r: Rect = { x: Math.min(sx, ex), y: Math.min(sy, ey), w: Math.abs(ex - sx), h: Math.abs(ey - sy) }
          const x2 = Math.min(d.snapshot.width, r.x + r.w)
          const y2 = Math.min(d.snapshot.height, r.y + r.h)
          const x1 = Math.max(0, r.x)
          const y1 = Math.max(0, r.y)
          moved = true
          actions.setSelection(x2 > x1 && y2 > y1 ? { x: x1, y: y1, w: x2 - x1, h: y2 - y1 } : null)
        },
        up: () => {
          if (!moved) actions.setSelection(null)
        },
      }
    }
    if (active === 'bucket') {
      actions.floodFill(Math.floor(start.x), Math.floor(start.y))
      return null
    }
    if (active === 'gradient') {
      const dpr = actions.viewport.dpr
      let end = { x: start.x, y: start.y, cssX: start.cssX, cssY: start.cssY }
      const update = (ev: PointerEvent) => {
        const p = toDoc(d, canvas, ev)
        if (ev.shiftKey) {
          const dx = p.x - start.x
          const dy = p.y - start.y
          const angle = Math.round(Math.atan2(dy, dx) / (Math.PI / 4)) * (Math.PI / 4)
          const len = Math.hypot(dx, dy)
          const x = start.x + Math.cos(angle) * len
          const y = start.y + Math.sin(angle) * len
          end = { x, y, cssX: start.cssX + (x - start.x) * d.view.zoom, cssY: start.cssY + (y - start.y) * d.view.zoom }
        } else end = p
        guide.current = { x0: start.cssX * dpr, y0: start.cssY * dpr, x1: end.cssX * dpr, y1: end.cssY * dpr }
        actions.viewport.invalidate()
      }
      return {
        move: update,
        up: () => {
          guide.current = null
          actions.viewport.invalidate()
          actions.applyGradient(start.x, start.y, end.x, end.y)
        },
      }
    }
    const layerId = d.activeLayerId
    const layer = d.activeLayer
    if (!layer) return null
    if (!layer.visible) {
      store.set({ status: 'Could not use the tool because the target layer is hidden.' })
      return null
    }
    if (active === 'move') {
      let dx = 0
      let dy = 0
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          dx = Math.round(p.x - start.x)
          dy = Math.round(p.y - start.y)
          if (ev.shiftKey) {
            if (Math.abs(dx) > Math.abs(dy)) dy = 0
            else dx = 0
          }
          d.gpu.setOffset(layerId, dx, dy)
          actions.viewport.invalidate()
        },
        up: () => {
          if (dx === 0 && dy === 0) return
          void actions.translateLayer(layerId, dx, dy, () => d.gpu.setOffset(layerId, 0, 0)).finally(() => {
            d.gpu.setOffset(layerId, 0, 0)
            actions.viewport.invalidate()
          })
        },
      }
    }
    if (active === 'brush' || active === 'eraser') {
      const settings = active === 'eraser' ? store.state.eraser : store.state.brush
      const fg = store.state.fg
      const style = { tool: active, color: fg, size: settings.size, hardness: settings.hardness, opacity: settings.opacity, flow: settings.flow, clip: d.selection } as const
      const path = new DabPath(settings.size)
      d.gpu.beginStroke(style)
      const t0 = performance.now()
      meter.current.flush('idle')
      const feed = (samples: readonly PointerEvent[]) => {
        for (const s of samples) {
          const p = toDoc(d, canvas, s)
          d.gpu.addDabs(path.add(p.x, p.y))
        }
        actions.viewport.invalidate()
      }
      feed([e])
      let lastSample: { x: number; y: number; t: number } | null = { x: e.clientX, y: e.clientY, t: e.timeStamp }
      return {
        move: (ev) => {
          const samples = samplesOf(ev)
          meter.current.record(samples)
          let previous = lastSample
          for (const s of samples) {
            if (previous && Math.hypot(s.clientX - previous.x, s.clientY - previous.y) > 150) {
              console.log(
                `[input-jump] ${JSON.stringify({ from: previous, to: { x: s.clientX, y: s.clientY, t: s.timeStamp }, event: { x: ev.clientX, y: ev.clientY, t: ev.timeStamp }, samples: samples.length, downAt: { x: e.clientX, y: e.clientY, t: e.timeStamp } })}`,
              )
            }
            previous = { x: s.clientX, y: s.clientY, t: s.timeStamp }
          }
          lastSample = previous
          feed(samples)
        },
        up: () => {
          const rect = d.gpu.endStroke()
          meter.current.flush(active)
          actions.viewport.invalidate()
          perf.span('stroke', 'gpu', performance.now() - t0, { dabs: path.all.length / 2 })
          if (!rect) return
          const label = active === 'eraser' ? 'Eraser' : 'Brush Tool'
          void d
            .commit(
              label,
              [
                {
                  op: 'stroke.apply',
                  target_id: layerId,
                  args: { tool: active, color: [...fg], size: style.size, hardness: style.hardness, opacity: style.opacity, flow: style.flow, clip: style.clip, dabs: path.all },
                },
              ],
              { localLayer: layerId, verify: store.state.hud },
            )
            .catch((error) => store.set({ status: String(error) }))
        },
      }
    }
    return null
  }

  useEffect(() => {
    const canvas = canvasRef.current
    if (!canvas) return
    const down = (e: PointerEvent) => {
      const d = store.doc
      if (!d || e.button === 2) return
      if ((e.target as HTMLElement | null)?.className?.toString().startsWith('ruler')) return
      store.set({ menu: null })
      try {
        canvas.setPointerCapture(e.pointerId)
      } catch {}
      gesture.current = begin(e, d, canvas)
    }
    const move = (e: PointerEvent) => {
      const d = store.doc
      const box = canvas.getBoundingClientRect()
      cursor.current = { x: e.clientX - box.left, y: e.clientY - box.top }
      if (d) {
        const p = toDoc(d, canvas, e)
        setDocPoint({ x: Math.floor(p.x), y: Math.floor(p.y) })
      }
      if (gesture.current) gesture.current.move(e)
      else actions.viewport.invalidate()
    }
    const up = (e: PointerEvent) => {
      const g = gesture.current
      gesture.current = null
      g?.up(e)
    }
    const leave = () => {
      cursor.current = null
      actions.viewport.invalidate()
    }
    const wheel = (e: WheelEvent) => {
      e.preventDefault()
      const box = canvas.getBoundingClientRect()
      if (e.ctrlKey || e.metaKey || e.altKey) actions.zoomAt(Math.exp(-e.deltaY * 0.01), e.clientX - box.left, e.clientY - box.top)
      else actions.panBy(-e.deltaX, -e.deltaY)
    }
    const wrap = wrapRef.current!
    wrap.addEventListener('pointerdown', down)
    window.addEventListener('pointermove', move)
    window.addEventListener('pointerup', up)
    canvas.addEventListener('pointerleave', leave)
    canvas.addEventListener('wheel', wheel, { passive: false })
    return () => {
      wrap.removeEventListener('pointerdown', down)
      window.removeEventListener('pointermove', move)
      window.removeEventListener('pointerup', up)
      canvas.removeEventListener('pointerleave', leave)
      canvas.removeEventListener('wheel', wheel)
    }
  }, [])

  return (
    <div className="document-area">
      <div className="doc-tabs">
        {docs.map((d) => (
          <div key={d.id} className={d.id === doc?.id ? 'doc-tab active' : 'doc-tab'} onPointerDown={() => store.set({ activeDoc: d.id })}>
            <span>
              {d.snapshot.name} @ {Math.round(d.view.zoom * 100)}% ({d.activeLayer?.name ?? '—'}, RGB/8)
            </span>
            <span
              className="doc-tab-close"
              onPointerDown={(e) => {
                e.stopPropagation()
                actions.closeDocument(d.id)
              }}
            >
              <Icon name="x" size={12} />
            </span>
          </div>
        ))}
      </div>
      <div className="canvas-wrap" ref={wrapRef} style={{ cursor: spaceDown.current ? 'grab' : CURSORS[tool] }}>
        <canvas ref={canvasRef} className="viewport-canvas" />
        <TransformOverlay />
        {rulers ? <Rulers point={docPoint} /> : null}
        {!doc ? <StartScreen /> : null}
      </div>
      <div className="status-bar">
        {doc ? (
          <>
            <ZoomField key={`${doc.id}:${Math.round(doc.view.zoom * 1000)}`} zoom={doc.view.zoom} />
            <span className="sep" />
            <span>
              {doc.snapshot.width} px × {doc.snapshot.height} px (72 ppi)
            </span>
            <span className="sep" />
            <span>{docPoint ? `X ${docPoint.x}  Y ${docPoint.y}` : ''}</span>
            <span className="grow" />
            <PerfReadout />
          </>
        ) : (
          <span>{status}</span>
        )}
      </div>
    </div>
  )
}

function ZoomField({ zoom }: { zoom: number }) {
  return (
    <input
      className="zoom-field"
      defaultValue={`${+(zoom * 100).toFixed(2)}%`}
      onKeyDown={(e) => {
        e.stopPropagation()
        if (e.key === 'Enter') {
          actions.zoomTo(parseFloat((e.target as HTMLInputElement).value))
          ;(e.target as HTMLInputElement).blur()
        }
      }}
    />
  )
}

function PerfReadout() {
  const hud = useApp((s) => s.hud)
  const [, tick] = useState(0)
  useEffect(() => {
    if (!hud) return
    const t = setInterval(() => tick((n) => n + 1), 500)
    return () => clearInterval(t)
  }, [hud])
  const status = useApp((s) => s.status)
  if (!hud) return <span className="muted">{status}</span>
  const fmt = (name: string) => {
    const s = perf.summary(name)
    return s ? `${s.p50.toFixed(1)}/${s.p95.toFixed(1)}` : '–'
  }
  return (
    <span className="mono muted">
      frame {fmt('frame:cpu')} · stroke→sync {fmt('sync:receipt')} · commit {fmt('edit:Brush Tool')} · input gap {fmt('input:gap')} ms · golden Δ{' '}
      {perf.summary('golden:maxdiff')?.max ?? '–'}
    </span>
  )
}

function StartScreen() {
  const engine = useApp((s) => s.engine)
  const gpuError = useApp((s) => s.gpuError)
  return (
    <div className="start-screen">
      <div className="start-card">
        <div className="start-title">Dopame PS</div>
        <div className="start-sub">{engine ? `WebGPU · ${engine.info.adapter}` : (gpuError ?? 'Starting…')}</div>
        <div className="start-actions">
          <button className="primary" onPointerUp={() => store.set({ dialog: 'new' })}>
            <Icon name="filePlus" size={15} /> New file
          </button>
          <button onPointerUp={() => void actions.openPng()}>
            <Icon name="folder" size={15} /> Open…
          </button>
        </div>
      </div>
    </div>
  )
}
