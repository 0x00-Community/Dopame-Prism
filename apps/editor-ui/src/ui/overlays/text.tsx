import { docToScreen } from '../../model/viewXf.ts'
import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { viewport } from '../../platform/viewport.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { bounds, caretAt, imeAnchor, layoutText, pathCaret, pathSelection, rememberLayout, selectionRects, verticalCaretMove, type CaretKey, type TextLayout } from '../../paint/text.ts'
import { perf } from '../../platform/perf.ts'
import type { Rect, TextSpec } from '../../model/types.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'

const MAX_SCALE = 4
const MAX_PIXELS = 24_000_000

interface Shown {
  readonly key: string
  readonly layout: TextLayout
  readonly image: HTMLCanvasElement | null
}

let typedAt = 0

const ARROWS: ReadonlySet<string> = new Set(['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight'])

function picture(layout: TextLayout, rgba: Uint8Array): HTMLCanvasElement | null {
  const r = layout.rect
  if (!r || r.w <= 0 || r.h <= 0 || rgba.byteLength !== r.w * r.h * 4) return null
  const c = document.createElement('canvas')
  c.width = r.w
  c.height = r.h
  c.getContext('2d')?.putImageData(new ImageData(new Uint8ClampedArray(rgba), r.w, r.h), 0, 0)
  return c
}

function useWorkerLayout(spec: TextSpec | null, viewScale: number, view: { panX: number; panY: number; rotated: boolean }): Shown | null {
  const [shown, setShown] = useState<Shown | null>(null)
  const pending = useRef<{ busy: boolean; next: { spec: TextSpec; scale: number; key: string; clip?: Rect } | null }>({ busy: false, next: null })
  const area = spec ? Math.max(1, bounds(spec).w * bounds(spec).h) : 1
  const scale = view.rotated ? Math.min(MAX_SCALE, viewScale, Math.sqrt(MAX_PIXELS / area)) : Math.min(MAX_SCALE, viewScale)
  const k = scale / viewScale
  const clip: Rect | undefined = view.rotated
    ? undefined
    : {
        x: Math.floor(-view.panX * k) - 2,
        y: Math.floor(-view.panY * k) - 2,
        w: Math.ceil(viewport.width * viewport.dpr * k) + 4,
        h: Math.ceil(viewport.height * viewport.dpr * k) + 4,
      }
  const key = spec ? `${scale}|${JSON.stringify(clip)}|${JSON.stringify(spec)}` : ''
  useEffect(() => {
    if (!spec) return
    const q = pending.current
    q.next = { spec, scale, key, ...(clip ? { clip } : {}) }
    if (q.busy) return
    const pump = async () => {
      q.busy = true
      while (q.next) {
        const job = q.next
        q.next = null
        try {
          const { layout, rgba } = await layoutText(job.spec, job.scale, true, job.clip)
          if (job.scale !== 1) void layoutText(job.spec, 1, false).then((r) => rememberLayout(job.spec, r.layout)).catch(() => undefined)
          else rememberLayout(job.spec, layout)
          if (!q.next) setShown({ key: job.key, layout, image: picture(layout, rgba) })
        } catch {
          continue
        }
      }
      q.busy = false
    }
    void pump()
  }, [key])
  return spec ? shown : null
}

export function TextOverlay() {
  const doc = useDoc()
  const edit = useApp((s) => s.textEdit)
  const drag = useApp((s) => s.typePathDrag)
  const ref = useRef<HTMLCanvasElement>(null)
  const input = useRef<HTMLTextAreaElement>(null)
  const [blink, setBlink] = useState(true)
  const dpr = viewport.dpr
  const viewScale = doc ? doc.view.zoom * dpr : 1
  const shown = useWorkerLayout(edit?.spec ?? drag?.spec ?? null, viewScale, { panX: doc?.view.panX ?? 0, panY: doc?.view.panY ?? 0, rotated: !!doc?.view.rotation })
  const sel = edit?.sel ?? [edit?.spec.content.length ?? 0, edit?.spec.content.length ?? 0]
  useEffect(() => {
    if (!edit) return
    const t = setInterval(() => setBlink((b) => !b), 530)
    return () => clearInterval(t)
  }, [!!edit])
  useEffect(() => {
    if (edit && input.current && document.activeElement !== input.current) {
      input.current.value = edit.spec.content
      input.current.focus()
      input.current.setSelectionRange(edit.spec.content.length, edit.spec.content.length)
      actions.setTextSelection(edit.spec.content.length, edit.spec.content.length)
    }
  }, [edit?.layerId, edit?.spec.x, edit?.spec.y, !!edit])
  useOverlayCanvas(ref, (begin) => {
    const previewed = edit?.spec ?? drag?.spec
    if (!doc || !previewed) return
    const frame = begin(doc.view, dpr)
    if (!frame) return
    const { ctx } = frame
    const spec = previewed
    const ox = doc.view.panX
    const oy = doc.view.panY
    const l = shown?.layout
    const k = l ? viewScale / l.scale : 1
    const put = (x: number, y: number) => [x * k + ox, y * k + oy] as const
    if (edit?.mask) {
      ctx.fillStyle = 'rgba(255, 0, 0, 0.5)'
      ctx.fillRect(ox, oy, doc.snapshot.width * viewScale, doc.snapshot.height * viewScale)
      ctx.globalCompositeOperation = 'destination-out'
    }
    if (l?.rect && shown?.image) {
      const [x, y] = put(l.rect.x, l.rect.y)
      ctx.imageSmoothingEnabled = k !== 1
      ctx.drawImage(shown.image, x, y, l.rect.w * k, l.rect.h * k)
    }
    ctx.globalCompositeOperation = 'source-over'
    if (!edit) return
    if (l && typedAt > 0 && shown?.key.endsWith(JSON.stringify(spec))) {
      perf.span('text', 'key-to-pixels', performance.now() - typedAt, { chars: spec.content.length })
      typedAt = 0
    }
    if (!spec.path) {
      const b = bounds(spec)
      ctx.strokeStyle = 'rgba(160, 160, 160, 0.9)'
      ctx.lineWidth = dpr
      ctx.setLineDash([2 * dpr, 2 * dpr])
      ctx.strokeRect(Math.round(b.x * viewScale + ox) + 0.5, Math.round(b.y * viewScale + oy) + 0.5, Math.round(b.w * viewScale), Math.round(b.h * viewScale))
      ctx.setLineDash([])
    }
    if (!l) return
    const along = l.path_carets ? pathCaret(l, sel[1]) : null
    if (sel[1] > sel[0] && l.path_carets) {
      ctx.fillStyle = 'rgba(40, 110, 230, 0.35)'
      for (const [a, b] of pathSelection(l, sel[0], sel[1])) {
        ctx.beginPath()
        ctx.moveTo(...put(a[0], a[1]))
        ctx.lineTo(...put(a[2], a[3]))
        ctx.lineTo(...put(b[2], b[3]))
        ctx.lineTo(...put(b[0], b[1]))
        ctx.closePath()
        ctx.fill()
      }
    } else if (sel[1] > sel[0]) {
      ctx.fillStyle = 'rgba(40, 110, 230, 0.35)'
      for (const r of selectionRects(l, sel[0], sel[1])) {
        const [x, y] = put(r.x, r.y)
        ctx.fillRect(x, y, r.w * k, r.h * k)
      }
    } else if (blink && along) {
      ctx.strokeStyle = '#000000'
      ctx.lineWidth = Math.max(1, dpr)
      ctx.beginPath()
      ctx.moveTo(...put(along[0], along[1]))
      ctx.lineTo(...put(along[2], along[3]))
      ctx.stroke()
    } else if (blink) {
      const at = caretAt(l, sel[1])
      ctx.fillStyle = '#000000'
      const [x, y] = put(at.x, at.top)
      if (at.across !== undefined) ctx.fillRect(Math.round(x), Math.round(y), Math.round(at.across * k), Math.max(1, dpr))
      else ctx.fillRect(Math.round(x), Math.round(y), Math.max(1, dpr), Math.round((at.bottom - at.top) * k))
    }
  })
  if (doc && !edit && drag) return <canvas ref={ref} className="transform-overlay" />
  if (!doc || !edit) return null
  const anchor = imeAnchor(shown?.layout, edit.spec, sel[1])
  const [anchorX, anchorY] = docToScreen(doc.view, dpr, viewport.width * dpr, viewport.height * dpr, anchor.x, anchor.y)
  const track = (el: HTMLTextAreaElement) => actions.setTextSelection(Math.min(el.selectionStart, el.selectionEnd), Math.max(el.selectionStart, el.selectionEnd))
  return (
    <>
      <canvas ref={ref} className="transform-overlay" />
      <textarea
        ref={input}
        className="text-input"
        style={{ left: anchorX / dpr, top: anchorY / dpr }}
        onInput={(e) => {
          const el = e.target as HTMLTextAreaElement
          typedAt = performance.now()
          actions.updateText({ content: el.value })
          track(el)
          setBlink(true)
        }}
        onSelect={(e) => track(e.target as HTMLTextAreaElement)}
        onKeyUp={(e) => track(e.target as HTMLTextAreaElement)}
        onBlur={() => {
          setTimeout(() => {
            const active = document.activeElement
            if (input.current && (!active || active === document.body)) input.current.focus()
          }, 0)
        }}
        onKeyDown={(e) => {
          e.stopPropagation()
          const layout = shown?.layout
          if (edit.spec.vertical && layout && ARROWS.has(e.key) && !e.metaKey && !e.altKey && !e.ctrlKey) {
            e.preventDefault()
            const el = e.currentTarget
            const backward = el.selectionDirection === 'backward'
            const anchorAt = backward ? el.selectionEnd : el.selectionStart
            const focusAt = backward ? el.selectionStart : el.selectionEnd
            const moved = verticalCaretMove(layout, el.value, e.shiftKey ? focusAt : e.key === 'ArrowUp' || e.key === 'ArrowLeft' ? el.selectionStart : el.selectionEnd, e.key as CaretKey)
            if (e.shiftKey) el.setSelectionRange(Math.min(anchorAt, moved), Math.max(anchorAt, moved), moved < anchorAt ? 'backward' : 'forward')
            else el.setSelectionRange(moved, moved)
            track(el)
            setBlink(true)
          } else if (e.key === 'Escape') {
            e.preventDefault()
            actions.cancelText()
          } else if (e.key === 'Enter' && (e.metaKey || e.ctrlKey)) {
            e.preventDefault()
            actions.commitText()
          }
        }}
      />
    </>
  )
}
