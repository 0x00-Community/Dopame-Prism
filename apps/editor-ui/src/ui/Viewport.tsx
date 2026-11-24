import { profileMark } from '../core/colorProfile.ts'
import { setPointer } from '../core/pointer.ts'
import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { store, useApp, useDoc } from '../core/store.ts'
import { Rulers } from './Rulers.tsx'
import { CropOverlay } from './CropOverlay.tsx'
import { TextOverlay } from './TextOverlay.tsx'
import { SelectionOverlay } from './SelectionOverlay.tsx'
import { PathOverlay } from './PathOverlay.tsx'
import { TransformOverlay } from './TransformOverlay.tsx'
import { WarpOverlay } from './WarpOverlay.tsx'
import { TiltShiftOverlay } from './TiltShiftOverlay.tsx'
import { IrisOverlay } from './IrisOverlay.tsx'
import { PuppetOverlay } from './PuppetOverlay.tsx'
import { FieldBlurOverlay } from './FieldBlurOverlay.tsx'
import { GuideOverlay } from './GuideOverlay.tsx'
import { Icon } from './widgets.tsx'
import { CURSORS, InputMeter, toDoc, type Gesture } from './viewport/input.ts'
import { PerfReadout } from './viewport/PerfReadout.tsx'
import { StartScreen } from './viewport/StartScreen.tsx'
import { ZoomField } from './viewport/ZoomField.tsx'
import { useRenderLoop } from './viewport/renderLoop.ts'
import { begin } from './viewport/gestures/index.ts'
import { trackMagnetic } from './viewport/gestures/select.ts'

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
  const lastDown = useRef({ x: 0, y: 0, t: 0 })

  useRenderLoop(canvasRef, wrapRef, cursor, spaceDown, guide)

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

  useEffect(() => {
    const canvas = canvasRef.current
    if (!canvas) return
    const down = (e: PointerEvent) => {
      const d = store.doc
      if (!d) return
      if (e.button === 2 || (e.button === 0 && e.ctrlKey && !e.metaKey)) {
        e.preventDefault()
        const x = e.clientX
        const y = e.clientY
        if (store.state.tool !== 'move') {
          store.set({ menu: null, canvasMenu: { x, y, layers: null } })
          return
        }
        const p = toDoc(d, canvas, e)
        void d.layersAt(Math.floor(p.x), Math.floor(p.y)).then((layers) => store.set({ menu: null, canvasMenu: { x, y, layers } }))
        return
      }
      if ((e.target as HTMLElement | null)?.className?.toString().startsWith('ruler')) return
      if (store.state.menu || store.state.flyout || document.querySelector('.dropdown-list, .pop-slider-pop')) {
        store.set({ menu: null, flyout: null })
        return
      }
      try {
        canvas.setPointerCapture(e.pointerId)
      } catch {}
      gesture.current = begin({ e, d, canvas, spaceDown, guide, lastDown, meter })
    }
    const move = (e: PointerEvent) => {
      const d = store.doc
      const box = canvas.getBoundingClientRect()
      cursor.current = { x: e.clientX - box.left, y: e.clientY - box.top }
      if (d) {
        const p = toDoc(d, canvas, e)
        setDocPoint({ x: Math.floor(p.x), y: Math.floor(p.y) })
        setPointer({ x: Math.floor(p.x), y: Math.floor(p.y) })
        const draft = store.state.draft
        if (draft?.kind === 'polygon' && draft.magnetic) trackMagnetic(p.x, p.y)
        else if (draft?.kind === 'polygon' && draft.cursor) store.set({ draft: { ...draft, cursor: [p.x, p.y] } })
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
    const noMenu = (e: Event) => e.preventDefault()
    wrap.addEventListener('contextmenu', noMenu)
    window.addEventListener('pointermove', move)
    window.addEventListener('pointerup', up)
    window.addEventListener('pointercancel', up)
    canvas.addEventListener('pointerleave', leave)
    canvas.addEventListener('wheel', wheel, { passive: false })
    return () => {
      wrap.removeEventListener('pointerdown', down)
      wrap.removeEventListener('contextmenu', noMenu)
      window.removeEventListener('pointermove', move)
      window.removeEventListener('pointerup', up)
      window.removeEventListener('pointercancel', up)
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
              {d.snapshot.name} @ {Math.round(d.view.zoom * 100)}% ({d.activeLayer?.name ?? '—'}, {d.quickMask ? 'Quick Mask/8' : d.maskTarget ? 'Layer Mask/8' : `RGB/8${profileMark(d.snapshot.color?.profile)}`})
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
        <WarpOverlay />
        <TiltShiftOverlay />
        <IrisOverlay />
        <PuppetOverlay />
        <FieldBlurOverlay />
        <SelectionOverlay />
        <PathOverlay />
        <GuideOverlay />
        <CropOverlay />
        <TextOverlay />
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
