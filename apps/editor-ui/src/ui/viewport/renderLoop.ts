import { checkerOf } from '../../core/prefs.ts'
import { useEffect, type RefObject } from 'react'
import * as actions from '../../core/actions.ts'
import { perf } from '../../core/perf.ts'
import { store } from '../../core/store.ts'
import { extraShown } from '../../core/extras.ts'
import { forward, invert } from '../../tools/affine.ts'

export function useRenderLoop(
  canvasRef: RefObject<HTMLCanvasElement | null>,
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
    const resize = () => {
      const box = wrap.getBoundingClientRect()
      const dpr = window.devicePixelRatio || 1
      const moved = actions.viewport.width !== Math.max(1, box.width) || actions.viewport.height !== Math.max(1, box.height) || actions.viewport.dpr !== dpr
      actions.viewport.width = Math.max(1, box.width)
      actions.viewport.height = Math.max(1, box.height)
      actions.viewport.dpr = dpr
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
      d.display.attach(canvas)
      const settings = store.state.tool === 'eraser' || store.state.tool === 'backgroundEraser' ? store.state.eraser : store.state.brush
      const brushy = ['brush', 'pencil', 'colorReplace', 'patternStamp', 'eraser', 'backgroundEraser', 'quickSelection', 'cloneStamp', 'historyBrush', 'healing', 'spotHealing', 'dodge', 'burn', 'sponge', 'blur', 'sharpen', 'smudge'].includes(store.state.tool)
      const c = cursor.current
      const prefs = store.state.prefs
      const tipShown = prefs.paintingCursor === 'normal' || prefs.paintingCursor === 'full'
      const tipRadius = prefs.paintingCursor === 'full' ? settings.size / 2 : (settings.size / 2) * (0.5 + 0.5 * Math.min(1, Math.max(0, settings.hardness)))
      d.display.frame({
        zoom: d.view.zoom,
        panX: d.view.panX,
        panY: d.view.panY,
        rotation: d.view.rotation,
        checker: checkerOf(store.state.prefs),
        dpr: actions.viewport.dpr,
        selectionOffset: store.state.draft?.kind === 'move' ? [store.state.draft.dx, store.state.draft.dy] : [0, 0],
        hideSelection: !!store.state.transform?.selection || (store.state.selectionView === 0 && !extraShown(store.state, 'selectionEdges')),
        selectionView: store.state.selectionView,
        selectionInverse: store.state.transform?.outline ? invert(actions.transformAffine(store.state.transform) ?? forward(store.state.transform)) : null,
        cursor: brushy && c && !spaceDown.current && tipShown ? { x: c.x * actions.viewport.dpr, y: c.y * actions.viewport.dpr, radius: tipRadius, ...(store.state.tool !== 'smudge' ? { angle: settings.angle - d.view.rotation, roundness: settings.roundness } : {}) } : null,
        line: guide.current,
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
    actions.viewport.invalidate = invalidate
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
      if (actions.viewport.invalidate === invalidate) actions.viewport.invalidate = () => {}
    }
  }, [])
}
