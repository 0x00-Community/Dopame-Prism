import { canvasCursor } from '../../platform/prefs.ts'
import { setPointer } from '../hooks/pointer.ts'
import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { Rulers } from '../overlays/rulers.tsx'
import { CropOverlay, PerspectiveCropOverlay } from '../overlays/crop.tsx'
import { TextOverlay } from '../overlays/text.tsx'
import { SelectionOverlay } from '../overlays/selection.tsx'
import { PathOverlay } from '../overlays/path.tsx'
import { TransformOverlay } from '../overlays/transform.tsx'
import { WarpOverlay } from '../overlays/warp.tsx'
import { TiltShiftOverlay } from '../overlays/tiltShift.tsx'
import { IrisOverlay } from '../overlays/iris.tsx'
import { PuppetOverlay } from '../overlays/puppet.tsx'
import { PerspectiveWarpOverlay } from '../overlays/perspectiveWarp.tsx'
import { AnnotationOverlay } from '../overlays/annotation.tsx'
import { ContentAwareFillOverlay } from '../overlays/contentAwareFill.tsx'
import { RemoveStrokesOverlay } from '../overlays/removeStrokes.tsx'
import { SelectMaskOverlay } from '../overlays/selectMask.tsx'
import { FieldBlurOverlay } from '../overlays/fieldBlur.tsx'
import { GuideOverlay } from '../overlays/guide.tsx'
import { clearHud, PointerHud } from '../overlays/hud.tsx'
import { SymmetryOverlay } from '../overlays/symmetry.tsx'
import { dismissedPopover } from '../widgets/popover.tsx'
import { Icon } from '../widgets/widgets.tsx'
import { CURSORS, InputMeter, toDoc, type Gesture } from './input.ts'
import { PerfReadout } from './perfReadout.tsx'
import { StartScreen } from './startScreen.tsx'
import { ZoomField } from './zoomField.tsx'
import { DocTabs } from './docTabs.tsx'
import { useRenderLoop } from './renderLoop.ts'
import { springTools } from './gestures/spring.ts'
import { begin } from './gestures/index.ts'
import { guideAt } from '../../actions/guides.ts'
import type { DocumentSession } from '../../session/session.ts'
import { trackMagnetic } from './gestures/select.ts'
import { NoticeToast } from './notice.tsx'

function openCanvasMenu(d: DocumentSession, canvas: HTMLCanvasElement, e: PointerEvent): void {
  const x = e.clientX
  const y = e.clientY
  const s = store.state
  const p = toDoc(d, canvas, e)
  const box = canvas.getBoundingClientRect()
  const inside = p.x >= 0 && p.y >= 0 && p.x < d.snapshot.width && p.y < d.snapshot.height
  const guide = s.tool === 'move' ? guideAt(d, p.x, p.y) : null
  const target = { x: p.x, y: p.y, cssX: x - box.left, cssY: y - box.top, inside, guide, layers: null }
  if (!inside || !(e.metaKey || s.tool === 'move')) {
    store.set({ menu: null, canvasMenu: { x, y, target } })
    return
  }
  void d.layersAt(Math.floor(p.x), Math.floor(p.y)).then((layers) => {
    if (store.doc === d) store.set({ menu: null, canvasMenu: { x, y, target: { ...target, layers } } })
  })
}

export function Viewport() {
  const doc = useDoc()
  const docs = useApp((s) => s.docs)
  const tool = useApp((s) => s.tool)
  const picking = useApp((s) => s.adjustPick) !== null
  const masking = useApp((s) => s.selectMask) !== null
  const status = useApp((s) => s.status)
  const rulers = useApp((s) => s.rulers)
  const screen = useApp((s) => s.screenMode)
  const prefs = useApp((s) => s.prefs)
  const canvasRef = useRef<HTMLCanvasElement>(null)
  const overlayRef = useRef<HTMLCanvasElement>(null)
  const wrapRef = useRef<HTMLDivElement>(null)
  const gesture = useRef<Gesture | null>(null)
  const cursor = useRef<{ x: number; y: number } | null>(null)
  const guide = useRef<{ x0: number; y0: number; x1: number; y1: number } | null>(null)
  const spaceDown = useRef(false)
  const [docPoint, setDocPoint] = useState<{ x: number; y: number } | null>(null)
  const meter = useRef(new InputMeter())
  const lastDown = useRef({ x: 0, y: 0, t: 0 })

  useRenderLoop(canvasRef, overlayRef, wrapRef, cursor, spaceDown, guide)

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
      if ((e.target as HTMLElement | null)?.className?.toString().startsWith('ruler')) return
      if (e.button === 2 || (e.button === 0 && e.ctrlKey && !e.metaKey)) {
        e.preventDefault()
        openCanvasMenu(d, canvas, e)
        return
      }
      if (store.state.menu || dismissedPopover(e)) {
        store.set({ menu: null })
        return
      }
      try {
        canvas.setPointerCapture(e.pointerId)
      } catch {}
      springTools.gestureStart()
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
      clearHud()
      springTools.gestureEnd()
    }
    const leave = () => {
      cursor.current = null
      actions.viewport.invalidate()
    }
    const wheel = (e: WheelEvent) => {
      e.preventDefault()
      const box = canvas.getBoundingClientRect()
      if ((e.ctrlKey || e.metaKey || e.altKey) !== store.state.prefs.wheelZoom) actions.zoomAt(Math.exp(-e.deltaY * 0.01), e.clientX - box.left, e.clientY - box.top)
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
      {screen === 'standard' ? <DocTabs active={doc?.id} /> : null}
      <div className="canvas-wrap" ref={wrapRef} style={{ cursor: spaceDown.current ? 'grab' : picking ? 'crosshair' : masking ? 'none' : canvasCursor(CURSORS[tool], CURSORS[tool] === 'none', prefs) }}>
        <canvas ref={canvasRef} className="viewport-canvas" />
        <canvas ref={overlayRef} className="viewport-marks" width={0} height={0} />
        <TransformOverlay />
        <WarpOverlay />
        <TiltShiftOverlay />
        <IrisOverlay />
        <PuppetOverlay />
        <PerspectiveWarpOverlay />
        <AnnotationOverlay />
        <ContentAwareFillOverlay />
        <RemoveStrokesOverlay />
        <SelectMaskOverlay />
        <FieldBlurOverlay />
        <SelectionOverlay />
        <PathOverlay />
        <GuideOverlay />
        <SymmetryOverlay />
        <CropOverlay />
        <PerspectiveCropOverlay />
        <TextOverlay />
        <PointerHud />
        <NoticeToast />
        {rulers ? <Rulers point={docPoint} /> : null}
        {!doc ? <StartScreen /> : null}
      </div>
      <div className={screen === 'full' ? 'status-bar hidden' : 'status-bar'}>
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
