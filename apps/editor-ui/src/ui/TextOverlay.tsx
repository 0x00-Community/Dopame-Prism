import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { useApp, useDoc } from '../core/store.ts'
import { bounds, cssFont, layout, lineStart } from '../tools/text.ts'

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
    const scale = doc.view.zoom * dpr
    const spec = edit.spec
    const l = layout(spec, scale)
    const ox = doc.view.panX
    const oy = doc.view.panY
    ctx.font = cssFont(spec, scale)
    ctx.fillStyle = `rgb(${spec.color[0]}, ${spec.color[1]}, ${spec.color[2]})`
    ctx.textBaseline = 'alphabetic'
    ctx.textAlign = spec.align
    l.lines.forEach((line, i) => ctx.fillText(line, spec.x * scale + ox, (spec.y + i * spec.leading) * scale + oy))
    const b = bounds(spec)
    ctx.strokeStyle = 'rgba(160, 160, 160, 0.9)'
    ctx.lineWidth = dpr
    ctx.setLineDash([2 * dpr, 2 * dpr])
    ctx.strokeRect(Math.round(b.x * scale + ox) + 0.5, Math.round(b.y * scale + oy) + 0.5, Math.round(b.w * scale), Math.round(b.h * scale))
    ctx.setLineDash([])
    if (blink) {
      const before = spec.content.slice(0, caret).split('\n')
      const row = before.length - 1
      const col = before[row] ?? ''
      ctx.textAlign = 'left'
      const x = lineStart(spec, l.widths[row] ?? 0, scale) + ctx.measureText(col).width + ox
      const base = (spec.y + row * spec.leading) * scale + oy
      ctx.fillStyle = '#000000'
      ctx.fillRect(Math.round(x), Math.round(base - l.ascent), Math.max(1, dpr), Math.round(l.ascent + l.descent))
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
