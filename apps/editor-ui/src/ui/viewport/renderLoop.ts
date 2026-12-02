import { checkerOf, pasteboardOf } from '../../platform/prefs.ts'
import { pasteboardRects } from '../../model/artboard.ts'
import { useEffect, type RefObject } from 'react'
import * as actions from '../../actions/index.ts'
import { setViewport, viewport, viewportPort } from '../../platform/viewport.ts'
import { perf } from '../../platform/perf.ts'
import { store } from '../../state/store.ts'
import { extraShown } from '../../state/extras.ts'
import { forward, invert } from '../../model/geometry/affine.ts'
import { cloneMatrix } from '../../state/cloneSource.ts'
import type { ViewState } from '../../model/display.ts'
import type { DocumentSession } from '../../session/session.ts'
import { screenToDoc, viewAngle } from '../../model/viewXf.ts'

function overlayOf(d: DocumentSession, c: { x: number; y: number } | null, space: boolean, radius: number): ViewState['cloneOverlay'] {
  const s = store.state
  const src = s.cloneSource
  const ov = s.cloneOverlay
  if ((s.tool !== 'cloneStamp' && s.tool !== 'healing') || !src || !c || space || !ov.show || (ov.autoHide && d.display.stroking)) return null
  const dpr = viewport.dpr
  const [x, y] = screenToDoc(d.view, dpr, viewport.width * dpr, viewport.height * dpr, c.x * dpr, c.y * dpr)
  const offset: readonly [number, number] = s.cloneAligned && s.cloneOffset ? s.cloneOffset : [Math.round(x - src.x), Math.round(y - src.y)]
  const m = cloneMatrix(src, offset, s.cloneXf) ?? [1, 0, 0, 1, -offset[0], -offset[1]]
  return { m, opacity: ov.opacity / 100, invert: ov.invert, clip: ov.clipped ? [c.x * dpr, c.y * dpr, radius * d.view.zoom * dpr] : null }
}

export function useRenderLoop(
  canvasRef: RefObject<HTMLCanvasElement | null>,
  overlayRef: RefObject<HTMLCanvasElement | null>,
  wrapRef: RefObject<HTMLDivElement | null>,
  cursor: RefObject<{ x: number; y: number } | null>,
  spaceDown: RefObject<boolean>,
  guide: RefObject<{ x0: number; y0: number; x1: number; y1: number } | null>,
): void {
  useEffect(() => {
    const canvas = canvasRef.current
    const wrap = wrapRef.current
    if (!canvas || !wrap) return
    let raf = 0
    let needs = true
    let ants: ReturnType<typeof setTimeout> | null = null
    let unmounted = false
    const last = viewportPort()
    const port = { width: last.width, height: last.height, dpr: last.dpr, invalidate: () => {} }
    const resize = () => {
      const box = wrap.getBoundingClientRect()
      const dpr = window.devicePixelRatio || 1
      const moved = port.width !== Math.max(1, box.width) || port.height !== Math.max(1, box.height) || port.dpr !== dpr
      port.width = Math.max(1, box.width)
      port.height = Math.max(1, box.height)
      port.dpr = dpr
      if (moved) store.doc?.changed()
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
      if (!d || unmounted) return
      const t0 = performance.now()
      d.display.attach(canvas, overlayRef.current)
      const settings = store.state.tool === 'eraser' || store.state.tool === 'backgroundEraser' ? store.state.eraser : store.state.brush
      const sm = store.state.selectMask
      const brushy = sm !== null || ['brush', 'pencil', 'colorReplace', 'patternStamp', 'eraser', 'backgroundEraser', 'quickSelection', 'cloneStamp', 'historyBrush', 'healing', 'spotHealing', 'remove', 'dodge', 'burn', 'sponge', 'blur', 'sharpen', 'smudge', 'mixer'].includes(store.state.tool)
      const c = cursor.current
      const prefs = store.state.prefs
      const tipShown = prefs.paintingCursor === 'normal' || prefs.paintingCursor === 'full'
      const tipRadius = sm ? sm.size / 2 : prefs.paintingCursor === 'full' ? settings.size / 2 : (settings.size / 2) * (0.5 + 0.5 * Math.min(1, Math.max(0, settings.hardness)))
      d.display.frame({
        zoom: d.view.zoom,
        panX: d.view.panX,
        panY: d.view.panY,
        rotation: d.view.rotation,
        flip: !!d.view.flip,
        checker: checkerOf(store.state.prefs),
        background: pasteboardOf(store.state.prefs),
        artboards: pasteboardRects(d.snapshot.nodes, store.state.layerOffset, store.state.artboardDraft),
        dpr: viewport.dpr,
        selectionOffset: store.state.draft?.kind === 'move' ? [store.state.draft.dx, store.state.draft.dy] : [0, 0],
        hideSelection: !!store.state.transform?.selection || (store.state.selectionView === 0 && !extraShown(store.state, 'selectionEdges')),
        selectionView: store.state.selectionView,
        selectionInverse: store.state.transform?.outline ? invert(actions.transformAffine(store.state.transform) ?? forward(store.state.transform)) : null,
        cursor: brushy && c && !spaceDown.current && (tipShown || sm) ? { x: c.x * viewport.dpr, y: c.y * viewport.dpr, radius: tipRadius, ...(!sm && store.state.tool !== 'smudge' && store.state.tool !== 'mixer' ? { angle: viewAngle(d.view, settings.angle), roundness: settings.roundness } : {}) } : null,
        line: guide.current,
        cloneOverlay: overlayOf(d, c, spaceDown.current, tipShown ? tipRadius : settings.size / 2),
        time: time / 1000,
      })
      perf.sample('frame:cpu', performance.now() - t0)
      if (d.selection && !ants) {
        ants = setTimeout(() => {
          ants = null
          if (!raf && !unmounted) raf = requestAnimationFrame(tick)
        }, 100)
      }
      if (needs) needs = false
    }
    const invalidate = () => {
      needs = true
      if (!raf && !unmounted) raf = requestAnimationFrame(tick)
    }
    port.invalidate = invalidate
    setViewport(port)
    resize()
    invalidate()
    window.addEventListener('resize', resize)
    const timer = setInterval(resize, 500)
    return () => {
      unmounted = true
      window.removeEventListener('resize', resize)
      clearInterval(timer)
      if (raf) cancelAnimationFrame(raf)
      if (ants) clearTimeout(ants)
      if (viewportPort() === port) setViewport({ width: port.width, height: port.height, dpr: port.dpr, invalidate: () => {} })
    }
  }, [])
}
