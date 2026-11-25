import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { bounds, caretAt, drawText, layout } from '../../paint/text.ts'

export function TextOverlay() {
  const doc = useDoc()
  const edit = useApp((s) => s.textEdit)
  const ref = useRef<HTMLCanvasElement>(null)
  const input = useRef<HTMLTextAreaElement>(null)
  const [caret, setCaret] = useState(0)
  const [blink, setBlink] = useState(true)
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
      setCaret(edit.spec.content.length)
    }
  }, [edit?.layerId, edit?.spec.x, edit?.spec.y, !!edit])
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !edit) return
    const dpr = actions.viewport.dpr
    const w = Math.round(actions.viewport.width * dpr)
    const h = Math.round(actions.viewport.height * dpr)
    if (canvas.width !== w) canvas.width = w
    if (canvas.height !== h) canvas.height = h
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.clearRect(0, 0, w, h)
    if (doc) applyViewRotation(ctx, doc.view, w, h)
    const scale = doc.view.zoom * dpr
    const spec = edit.spec
    const l = layout(spec, scale)
    const ox = doc.view.panX
    const oy = doc.view.panY
    if (edit.mask) {
      ctx.fillStyle = 'rgba(255, 0, 0, 0.5)'
      ctx.fillRect(ox, oy, doc.snapshot.width * scale, doc.snapshot.height * scale)
      ctx.globalCompositeOperation = 'destination-out'
      ctx.fillStyle = '#000000'
      drawText(ctx, spec, l, scale, ox, oy)
      ctx.globalCompositeOperation = 'source-over'
    } else {
      ctx.fillStyle = `rgb(${spec.color[0]}, ${spec.color[1]}, ${spec.color[2]})`
      drawText(ctx, spec, l, scale, ox, oy)
    }
    const b = spec.box ? { x: spec.x, y: spec.y, w: spec.box.w, h: spec.box.h } : bounds(spec)
    ctx.strokeStyle = 'rgba(160, 160, 160, 0.9)'
    ctx.lineWidth = dpr
    ctx.setLineDash([2 * dpr, 2 * dpr])
    ctx.strokeRect(Math.round(b.x * scale + ox) + 0.5, Math.round(b.y * scale + oy) + 0.5, Math.round(b.w * scale), Math.round(b.h * scale))
    ctx.setLineDash([])
    if (blink) {
      const at = caretAt(spec, l, caret, scale)
      ctx.fillStyle = '#000000'
      if (at.across !== undefined) ctx.fillRect(Math.round(at.x + ox), Math.round(at.baseline + oy), Math.round(at.across), Math.max(1, dpr))
      else ctx.fillRect(Math.round(at.x + ox), Math.round(at.baseline + oy - l.ascent), Math.max(1, dpr), Math.round(l.ascent + l.descent))
    }
  })
  if (!doc || !edit) return null
  return (
    <>
      <canvas ref={ref} className="transform-overlay" />
      <textarea
        ref={input}
        className="text-input"
        style={{ left: edit.spec.x * doc.view.zoom + doc.view.panX / actions.viewport.dpr, top: edit.spec.y * doc.view.zoom + doc.view.panY / actions.viewport.dpr }}
        onInput={(e) => {
          const el = e.target as HTMLTextAreaElement
          actions.updateText({ content: el.value })
          setCaret(el.selectionStart ?? el.value.length)
          setBlink(true)
        }}
        onKeyUp={(e) => setCaret((e.target as HTMLTextAreaElement).selectionStart ?? 0)}
        onBlur={() => {
          setTimeout(() => {
            const active = document.activeElement
            if (input.current && (!active || active === document.body)) input.current.focus()
          }, 0)
        }}
        onKeyDown={(e) => {
          e.stopPropagation()
          if (e.key === 'Escape') {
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
