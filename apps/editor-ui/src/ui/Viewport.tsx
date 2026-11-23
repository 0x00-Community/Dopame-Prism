import { setPointer } from '../core/pointer.ts'
import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { effectiveLocks, pixelSubtree } from '../core/layerTree.ts'
import { deleteAnchor, hitAnchor, hitHandle, hitSubpath, moveAnchor, moveHandle, moveSubpath, pathOf, hitSegment, insertAnchor, convertAnchor } from '../core/paths.ts'
import { perf } from '../core/perf.ts'
import type { DocumentSession } from '../core/session.ts'
import type { LockName } from '../core/types.ts'
import { store, useApp, useDoc, type SelectionMode, type ToolId } from '../core/store.ts'
import { DabPath } from '../tools/dabs.ts'
import { HANDLES, handlePoint, inside, scaleBy, centre, corners, forward, invert } from '../tools/affine.ts'
import { dragQuad, insideQuad, moveQuad, quadCentre, quadHandle, rotateQuad, type Quad, type QuadMode } from '../tools/projective.ts'
import { Rulers } from './Rulers.tsx'
import { CropOverlay, cropHandleAt } from './CropOverlay.tsx'
import { TextOverlay } from './TextOverlay.tsx'
import { bounds as textBounds } from '../tools/text.ts'
import { SelectionOverlay } from './SelectionOverlay.tsx'
import { PathOverlay } from './PathOverlay.tsx'
import { TransformOverlay } from './TransformOverlay.tsx'
import { GuideOverlay } from './GuideOverlay.tsx'
import { guideAt, moveGuide, snapShift, snapValue } from '../core/guides.ts'
import { Icon } from './widgets.tsx'

interface Gesture {
  move(e: PointerEvent): void
  up(e: PointerEvent): void
}

const CURSORS: Record<ToolId, string> = {
  move: 'move',
  marquee: 'crosshair',
  ellipse: 'crosshair',
  lasso: 'crosshair',
  polygon: 'crosshair',
  wand: 'crosshair',
  quickSelection: 'none',
  crop: 'crosshair',
  pen: 'crosshair',
  addAnchor: 'crosshair',
  deleteAnchor: 'crosshair',
  convertPoint: 'crosshair',
  pathSelect: 'default',
  directSelect: 'default',
  type: 'text',
  rectangle: 'crosshair',
  roundedRect: 'crosshair',
  ellipseShape: 'crosshair',
  eyedropper: 'crosshair',
  ruler: 'crosshair',
  colorSampler: 'crosshair',
  brush: 'none',
  cloneStamp: 'none',
  historyBrush: 'none',
  healing: 'none',
  spotHealing: 'none',
  dodge: 'none',
  burn: 'none',
  sponge: 'none',
  blur: 'none',
  sharpen: 'none',
  smudge: 'none',
  eraser: 'none',
  bucket: 'crosshair',
  magicEraser: 'crosshair',
  backgroundEraser: 'none',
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

function modeOf(e: { shiftKey: boolean; altKey: boolean }): SelectionMode {
  if (e.shiftKey && e.altKey) return 'intersect'
  if (e.shiftKey) return 'add'
  if (e.altKey) return 'subtract'
  return store.state.select.mode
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
  const lastDown = useRef({ x: 0, y: 0, t: 0 })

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
      if (!d || unmounted) return
      const t0 = performance.now()
      d.display.attach(canvas)
      const settings = store.state.tool === 'eraser' || store.state.tool === 'backgroundEraser' ? store.state.eraser : store.state.brush
      const brushy = ['brush', 'eraser', 'backgroundEraser', 'quickSelection', 'cloneStamp', 'historyBrush', 'healing', 'spotHealing', 'dodge', 'burn', 'sponge', 'blur', 'sharpen', 'smudge'].includes(store.state.tool)
      const c = cursor.current
      d.display.frame({
        zoom: d.view.zoom,
        panX: d.view.panX,
        panY: d.view.panY,
        dpr: actions.viewport.dpr,
        selectionOffset: store.state.draft?.kind === 'move' ? [store.state.draft.dx, store.state.draft.dy] : [0, 0],
        hideSelection: !!store.state.transform?.selection,
        selectionInverse: store.state.transform?.outline ? invert(actions.transformAffine(store.state.transform) ?? forward(store.state.transform)) : null,
        cursor: brushy && c && !spaceDown.current ? { x: c.x * actions.viewport.dpr, y: c.y * actions.viewport.dpr, radius: settings.size / 2, ...(store.state.tool !== 'smudge' ? { angle: settings.angle, roundness: settings.roundness } : {}) } : null,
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
    if (store.state.dialog === 'colorRange' || store.state.dialog === 'replaceColor') {
      actions.sampleColorRange(start.x, start.y, e.shiftKey)
      return null
    }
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
        const [hx, hy] = transform.quad ? quadHandle(transform.quad, h) : handlePoint(transform, h)
        return Math.hypot((hx - start.x) * zoom, (hy - start.y) * zoom) <= 8
      })
      // Skew / Distort / Perspective: the mode from Edit > Transform, or ⌘ on a corner
      // (distort) or a side (skew) as in Photoshop. A selection's pixels and Transform
      // Selection stay affine: skew (side handles) only.
      const corner = !!handle && handle[0] !== 0 && handle[1] !== 0
      const affineOnly = !!transform.selection || !!transform.outline
      let quadMode: QuadMode | null = transform.mode ?? (e.metaKey ? (corner ? 'distort' : 'skew') : transform.quad ? 'distort' : null)
      if (quadMode && affineOnly && (quadMode !== 'skew' || corner)) quadMode = corner ? null : 'skew'
      if (handle && quadMode) {
        const mode = quadMode
        const startQuad = transform.quad ?? (corners(transform) as unknown as Quad)
        return {
          move: (ev) => {
            const p = toDoc(d, canvas, ev)
            actions.updateQuad(dragQuad(startQuad, handle, p.x - start.x, p.y - start.y, mode))
          },
          up: () => undefined,
        }
      }
      if (transform.quad) {
        const q = transform.quad
        if (insideQuad(q, start.x, start.y)) {
          return {
            move: (ev) => {
              const p = toDoc(d, canvas, ev)
              actions.updateQuad(moveQuad(q, p.x - start.x, p.y - start.y))
            },
            up: () => undefined,
          }
        }
        const [qcx, qcy] = quadCentre(q)
        const qa0 = Math.atan2(start.y - qcy, start.x - qcx)
        return {
          move: (ev) => {
            const p = toDoc(d, canvas, ev)
            let angle = Math.atan2(p.y - qcy, p.x - qcx) - qa0
            if (ev.shiftKey) angle = Math.round(angle / (Math.PI / 12)) * (Math.PI / 12)
            actions.updateQuad(rotateQuad(q, angle))
          },
          up: () => undefined,
        }
      }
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
    if (active === 'colorSampler') {
      // Color Sampler: click adds a sampler (up to four), Option-click removes the nearest.
      const x = Math.floor(start.x)
      const y = Math.floor(start.y)
      const list = store.state.samplers
      if (e.altKey) {
        const reach = 8 / d.view.zoom
        const i = list.findIndex((s) => Math.hypot(s.x - x, s.y - y) <= reach)
        if (i >= 0) store.set({ samplers: list.filter((_, k) => k !== i) })
      } else if (list.length < 4 && x >= 0 && y >= 0 && x < d.snapshot.width && y < d.snapshot.height) {
        store.set((s) => ({ samplers: [...s.samplers, { x, y }], panels: { ...s.panels, info: true } }))
      }
      actions.viewport.invalidate()
      return null
    }
    if (active === 'ruler') {
      // Ruler tool: drag a measuring line (Shift: multiples of 45°).
      const x0 = start.x
      const y0 = start.y
      store.set({ ruler: { x0, y0, x1: x0, y1: y0 } })
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          let x1 = p.x
          let y1 = p.y
          if (ev.shiftKey) {
            const step = Math.PI / 4
            const a = Math.round(Math.atan2(y1 - y0, x1 - x0) / step) * step
            const len = Math.hypot(x1 - x0, y1 - y0)
            x1 = x0 + Math.cos(a) * len
            y1 = y0 + Math.sin(a) * len
          }
          store.set({ ruler: { x0, y0, x1, y1 } })
          actions.viewport.invalidate()
        },
        up: () => undefined,
      }
    }
    if (active === 'eyedropper') {
      const pick = (p: { x: number; y: number }) => {
        const x = Math.floor(p.x)
        const y = Math.floor(p.y)
        if (x < 0 || y < 0 || x >= d.snapshot.width || y >= d.snapshot.height) return
        void d.sampleComposite(x, y).then((px) => store.set({ fg: [px[0]!, px[1]!, px[2]!] }))
      }
      pick(start)
      return { move: (ev) => pick(toDoc(d, canvas, ev)), up: () => undefined }
    }
    const moveSelection = (orClick: () => void): Gesture => {
      let dx = 0
      let dy = 0
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          dx = Math.round(p.x - start.x)
          dy = Math.round(p.y - start.y)
          store.set({ draft: { kind: 'move', dx, dy } })
          actions.viewport.invalidate()
        },
        up: () => {
          if (dx === 0 && dy === 0) {
            store.set({ draft: null })
            return orClick()
          }
          void actions.translateSelection(dx, dy).finally(() => {
            store.set({ draft: null })
            actions.viewport.invalidate()
          })
        },
      }
    }
    if (active === 'pathSelect' || active === 'directSelect') {
      // Path Selection drags a subpath; Direct Selection drags an anchor (with its
      // handles) or one handle of the selected anchor (Option: independently).
      const tol = 6 / d.view.zoom
      let path = pathOf(d.snapshot.paths, store.state.activePath)
      if (!path || hitSubpath(path.subpaths, start.x, start.y, tol) === null) {
        const under = [...(d.snapshot.paths ?? [])].reverse().find((p) => hitSubpath(p.subpaths, start.x, start.y, tol) !== null)
        if (under) {
          actions.selectPath(under.id)
          path = under
        }
      }
      if (!path) return null
      const base = path.subpaths
      const id = path.id
      let edit: ((dx: number, dy: number, alt: boolean) => typeof base) | null = null
      let label = 'Drag Path'
      if (active === 'directSelect') {
        const handle = hitHandle(base, store.state.pathAnchor, start.x, start.y, tol)
        const anchor = handle ? store.state.pathAnchor : hitAnchor(base, start.x, start.y, tol)
        store.set({ pathAnchor: anchor })
        if (handle && anchor) {
          label = 'Drag Handle'
          edit = (dx, dy, alt) => {
            const a = base[anchor.subpath]!.anchors[anchor.index]!
            const [hx, hy] = handle === 'out' ? [a[4], a[5]] : [a[2], a[3]]
            return moveHandle(base, anchor, handle, hx + dx, hy + dy, alt)
          }
        } else if (anchor) {
          label = 'Drag Anchor Point'
          edit = (dx, dy) => moveAnchor(base, anchor, dx, dy)
        }
      } else {
        const s = hitSubpath(base, start.x, start.y, tol)
        if (s !== null) edit = (dx, dy) => moveSubpath(base, s, dx, dy)
      }
      if (!edit) return null
      let preview: typeof base | null = null
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          preview = edit!(p.x - start.x, p.y - start.y, ev.altKey)
          store.set({ pathPreview: preview })
        },
        up: () => {
          store.set({ pathPreview: null })
          if (preview) actions.editPath(id, preview, label)
        },
      }
    }
    if (active === 'addAnchor' || active === 'deleteAnchor' || active === 'convertPoint') {
      // The Pen group's editing tools on the selected path (or the one under the pointer).
      const tol = 6 / d.view.zoom
      let path = pathOf(d.snapshot.paths, store.state.activePath)
      if (!path || (hitSubpath(path.subpaths, start.x, start.y, tol) === null && !hitAnchor(path.subpaths, start.x, start.y, tol))) {
        const under = [...(d.snapshot.paths ?? [])].reverse().find((p) => hitSubpath(p.subpaths, start.x, start.y, tol) !== null)
        if (under) {
          actions.selectPath(under.id)
          path = under
        }
      }
      if (!path) return null
      const base = path.subpaths
      const id = path.id
      if (active === 'addAnchor') {
        const seg = hitSegment(base, start.x, start.y, tol)
        if (seg) actions.editPath(id, insertAnchor(base, seg), 'Add Anchor Point')
        return null
      }
      const anchor = hitAnchor(base, start.x, start.y, tol)
      if (active === 'deleteAnchor') {
        if (!anchor) return null
        const next = deleteAnchor(base, anchor)
        if (next.length === 0) actions.deletePath(id)
        else actions.editPath(id, next, 'Delete Anchor Point')
        store.set({ pathAnchor: null })
        return null
      }
      // Convert Point: on a handle of the selected anchor, move it alone; on an anchor,
      // drag pulls out smooth handles and a click makes it a corner.
      const handle = hitHandle(base, store.state.pathAnchor, start.x, start.y, tol)
      const ref = handle ? store.state.pathAnchor : anchor
      if (!ref) return null
      store.set({ pathAnchor: ref })
      let preview: typeof base | null = null
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          if (Math.hypot(p.cssX - start.cssX, p.cssY - start.cssY) < 3) return
          preview = handle ? moveHandle(base, ref, handle, p.x, p.y, true) : convertAnchor(base, ref, { x: p.x, y: p.y })
          store.set({ pathPreview: preview })
        },
        up: () => {
          store.set({ pathPreview: null })
          actions.editPath(id, preview ?? convertAnchor(base, ref, null), handle ? 'Drag Handle' : 'Convert Point')
        },
      }
    }
    if (active === 'pen') {
      // Click: corner anchor; drag: smooth anchor whose handle follows the pointer;
      // a click on the open subpath's first anchor closes it (Photoshop's Pen tool).
      const pathNow = pathOf(d.snapshot.paths, store.state.activePath)
      const open = store.state.penSubpath !== null ? pathNow?.subpaths[store.state.penSubpath] : undefined
      const first = open && !open.closed && open.anchors.length > 1 ? open.anchors[0]! : null
      const hitFirst = !!first && Math.hypot(first[0] - start.x, first[1] - start.y) * d.view.zoom <= 6
      const at = hitFirst && first ? { x: first[0], y: first[1] } : { x: start.x, y: start.y }
      let handle: { x: number; y: number } | null = null
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          if (!handle && Math.hypot(p.cssX - start.cssX, p.cssY - start.cssY) < 3) return
          handle = { x: p.x, y: p.y }
          store.set({ penDrag: { x: at.x, y: at.y, hx: p.x, hy: p.y } })
        },
        up: () => {
          store.set({ penDrag: null })
          actions.penAnchor(at.x, at.y, handle, hitFirst)
        },
      }
    }
    if (active === 'rectangle' || active === 'roundedRect' || active === 'ellipseShape') {
      const shape = active === 'rectangle' ? 'rect' : active === 'roundedRect' ? 'rounded_rect' : 'ellipse'
      const sx = Math.round(snapValue(d, 'x', start.x))
      const sy = Math.round(snapValue(d, 'y', start.y))
      const fill = store.state.fg
      const radius = store.state.shapeRadius
      let box: { x: number; y: number; w: number; h: number } | null = null
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          let dx = Math.round(snapValue(d, 'x', p.x)) - sx
          let dy = Math.round(snapValue(d, 'y', p.y)) - sy
          if (ev.shiftKey) {
            const side = Math.max(Math.abs(dx), Math.abs(dy))
            dx = Math.sign(dx || 1) * side
            dy = Math.sign(dy || 1) * side
          }
          const x0 = ev.altKey ? sx - dx : sx
          const y0 = ev.altKey ? sy - dy : sy
          box = { x: Math.min(x0, sx + dx), y: Math.min(y0, sy + dy), w: Math.abs(sx + dx - x0), h: Math.abs(sy + dy - y0) }
          store.set({ draft: { kind: 'shape', shape, ...box, radius, fill } })
        },
        up: () => {
          const b = box
          store.set({ draft: null })
          if (b && b.w >= 1 && b.h >= 1) actions.createShape(shape, b)
        },
      }
    }
    if (active === 'marquee' || active === 'ellipse' || active === 'lasso') {
      const mode = modeOf(e)
      if (mode === 'replace' && d.selected(start.x, start.y)) return moveSelection(() => actions.deselect())
      const abandon = () => {
        store.set({ draft: null })
        if (mode === 'replace') actions.deselect()
      }
      if (active === 'lasso') {
        const points = [start.x, start.y]
        store.set({ draft: { kind: 'lasso', points, cursor: null, mode } })
        return {
          move: (ev) => {
            for (const s of samplesOf(ev)) {
              const p = toDoc(d, canvas, s)
              const lx = points[points.length - 2]!
              const ly = points[points.length - 1]!
              if (Math.hypot(p.x - lx, p.y - ly) * d.view.zoom >= 1) points.push(p.x, p.y)
            }
            store.set({ draft: { kind: 'lasso', points, cursor: null, mode } })
          },
          up: () => {
            if (points.length < 6) return abandon()
            void actions.selectShape('Lasso', { kind: 'polygon', points }, mode).finally(() => store.set({ draft: null }))
          },
        }
      }
      const kind = active === 'marquee' ? 'rect' : 'ellipse'
      const round = (v: number) => (kind === 'rect' ? Math.round(v) : v)
      const snapX = (v: number) => round(snapValue(d, 'x', v))
      const snapY = (v: number) => round(snapValue(d, 'y', v))
      const sx = snapX(start.x)
      const sy = snapY(start.y)
      let box: { x: number; y: number; w: number; h: number } | null = null
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          let dx = snapX(p.x) - sx
          let dy = snapY(p.y) - sy
          if (ev.shiftKey && !e.shiftKey) {
            const side = Math.max(Math.abs(dx), Math.abs(dy))
            dx = Math.sign(dx || 1) * side
            dy = Math.sign(dy || 1) * side
          }
          const fromCentre = ev.altKey && !e.altKey
          const x0 = fromCentre ? sx - dx : sx
          const y0 = fromCentre ? sy - dy : sy
          box = { x: Math.min(x0, sx + dx), y: Math.min(y0, sy + dy), w: Math.abs(sx + dx - x0), h: Math.abs(sy + dy - y0) }
          store.set({ draft: { kind, ...box } })
        },
        up: () => {
          const b = box
          if (!b || b.w < 1 || b.h < 1) return abandon()
          void actions.selectShape(kind === 'rect' ? 'Rectangular Marquee' : 'Elliptical Marquee', { kind, ...b }, mode).finally(() => store.set({ draft: null }))
        },
      }
    }
    if (active === 'polygon') {
      const draft = store.state.draft
      const now = performance.now()
      const last = lastDown.current
      const double = now - last.t < 350 && Math.hypot(e.clientX - last.x, e.clientY - last.y) < 5
      lastDown.current = { x: e.clientX, y: e.clientY, t: now }
      if (draft?.kind === 'polygon') {
        const near = Math.hypot((draft.points[0]! - start.x) * d.view.zoom, (draft.points[1]! - start.y) * d.view.zoom) <= 8
        if ((near && draft.points.length >= 6) || double) actions.finishPolygon()
        else store.set({ draft: { ...draft, points: [...draft.points, start.x, start.y] } })
      } else {
        const mode = modeOf(e)
        const begin = () => store.set({ draft: { kind: 'polygon', points: [start.x, start.y], cursor: [start.x, start.y], mode } })
        if (mode === 'replace' && d.selected(start.x, start.y)) return moveSelection(begin)
        begin()
      }
      return null
    }
    if (active === 'type') {
      const edit = store.state.textEdit
      if (edit) {
        const b = textBounds(edit.spec)
        if (start.x >= b.x && start.x <= b.x + b.w && start.y >= b.y && start.y <= b.y + b.h) return null
        actions.commitText()
        return null
      }
      const hit = [...d.layers].reverse().find((n) => n.kind === 'text' && n.visible && start.x >= n.bounds.x && start.x <= n.bounds.x + n.bounds.w && start.y >= n.bounds.y && start.y <= n.bounds.y + n.bounds.h)
      if (hit) actions.editTextLayer(hit.id)
      else actions.beginText(start.x, start.y)
      return null
    }
    if (active === 'crop') {
      const W = d.snapshot.width
      const H = d.snapshot.height
      const box = store.state.crop ?? { x: 0, y: 0, w: W, h: H }
      const handle = cropHandleAt(box, start.x, start.y, 10 / d.view.zoom)
      const clampBox = (x0: number, y0: number, x1: number, y1: number) => {
        const ax = Math.max(0, Math.min(W, Math.round(Math.min(x0, x1))))
        const ay = Math.max(0, Math.min(H, Math.round(Math.min(y0, y1))))
        const bx = Math.max(0, Math.min(W, Math.round(Math.max(x0, x1))))
        const by = Math.max(0, Math.min(H, Math.round(Math.max(y0, y1))))
        return { x: ax, y: ay, w: bx - ax, h: by - ay }
      }
      const inBox = start.x >= box.x && start.x <= box.x + box.w && start.y >= box.y && start.y <= box.y + box.h
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          if (handle) {
            const x0 = handle[0] < 0 ? p.x : box.x
            const x1 = handle[0] > 0 ? p.x : box.x + box.w
            const y0 = handle[1] < 0 ? p.y : box.y
            const y1 = handle[1] > 0 ? p.y : box.y + box.h
            actions.setCrop(clampBox(x0, y0, x1, y1))
          } else if (inBox) {
            const dx = Math.max(-box.x, Math.min(W - box.x - box.w, Math.round(p.x - start.x)))
            const dy = Math.max(-box.y, Math.min(H - box.y - box.h, Math.round(p.y - start.y)))
            actions.setCrop({ ...box, x: box.x + dx, y: box.y + dy })
          } else actions.setCrop(clampBox(start.x, start.y, p.x, p.y))
        },
        up: () => undefined,
      }
    }
    if (active === 'wand') {
      actions.magicWand(Math.floor(start.x), Math.floor(start.y), modeOf(e))
      return null
    }
    if (active === 'backgroundEraser') {
      if (d.maskTarget || d.channelTarget) {
        store.set({ status: 'The background eraser works on layer pixels only.' })
        return null
      }
      if (!actions.guardLayer(d, { group: 'use the tool', hidden: 'use the tool', text: 'erasing it', locks: { verb: 'use the background eraser', refuse: ['pixels', 'transparent'] } })) return null
      const path = new DabPath(store.state.eraser.size, 0.25)
      path.add(start.x, start.y)
      let first = true
      let sent = 0
      let chain = Promise.resolve()
      let timer: ReturnType<typeof setTimeout> | null = null
      const send = () => {
        if (path.all.length === sent) return
        sent = path.all.length
        const dabs = [...path.all]
        const isFirst = first
        first = false
        chain = chain.then(() => actions.backgroundErase(dabs, isFirst))
      }
      send()
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          path.add(p.x, p.y)
          if (!timer) {
            timer = setTimeout(() => {
              timer = null
              send()
            }, 120)
          }
        },
        up: () => {
          if (timer) clearTimeout(timer)
          send()
        },
      }
    }
    if (active === 'quickSelection') {
      // Photoshop starts with New and switches to Add after the first stroke.
      const mode = modeOf(e)
      const size = store.state.brush.size
      const path = new DabPath(size, 0.25)
      path.add(start.x, start.y)
      let first = true
      let sent = 0
      let chain = Promise.resolve()
      let timer: ReturnType<typeof setTimeout> | null = null
      const send = () => {
        if (path.all.length === sent) return
        sent = path.all.length
        const dabs = [...path.all]
        const isFirst = first
        first = false
        chain = chain.then(() => actions.quickSelect(dabs, size, mode, isFirst))
      }
      send()
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          path.add(p.x, p.y)
          if (!timer) {
            timer = setTimeout(() => {
              timer = null
              send()
            }, 120)
          }
        },
        up: () => {
          if (timer) clearTimeout(timer)
          send()
          if (store.state.select.mode === 'replace') store.set((s) => ({ select: { ...s.select, mode: 'add' } }))
        },
      }
    }
    if (active === 'bucket') {
      actions.floodFill(Math.floor(start.x), Math.floor(start.y))
      return null
    }
    if (active === 'magicEraser') {
      actions.magicErase(Math.floor(start.x), Math.floor(start.y))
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
    if ((active === 'dodge' || active === 'burn' || active === 'sponge' || active === 'blur' || active === 'sharpen' || active === 'smudge') && (d.maskTarget || d.channelTarget)) {
      store.set({ status: 'This tool paints layer pixels only.' })
      return null
    }
    if (active === 'cloneStamp' || active === 'healing') {
      // Option-click sets the source; painting needs one (Photoshop's message).
      if (e.altKey) {
        store.set({ cloneSource: { x: Math.round(start.x), y: Math.round(start.y) }, cloneOffset: null, status: 'Clone source set.' })
        return null
      }
      if (!store.state.cloneSource) {
        store.set({ status: 'Could not use the clone stamp because the area to clone has not been defined (Option-click to define a source point).' })
        return null
      }
      if (d.maskTarget || d.channelTarget) {
        store.set({ status: 'The clone stamp paints layer pixels only.' })
        return null
      }
    }
    const toning = active === 'dodge' || active === 'burn' || active === 'sponge' || active === 'blur' || active === 'sharpen' || active === 'smudge'
    if ((active === 'spotHealing' || active === 'historyBrush') && (d.maskTarget || d.channelTarget)) {
      store.set({ status: active === 'historyBrush' ? 'The history brush paints layer pixels only.' : 'The spot healing brush paints layer pixels only.' })
      return null
    }
    const painting = active === 'brush' || active === 'eraser' || active === 'cloneStamp' || active === 'historyBrush' || active === 'healing' || active === 'spotHealing' || toning
    const movesGroup = active === 'move' && !d.selection
    const refuse: LockName[] = active === 'brush' ? ['pixels'] : active === 'eraser' ? ['pixels', 'transparent'] : active === 'move' ? (d.selection ? ['pixels', 'position', 'transparent'] : ['position']) : []
    const locks = { verb: `use the ${active} tool`, refuse }
    if (!actions.guardLayer(d, { hidden: 'use the tool', locks, ...(movesGroup ? {} : { group: 'use the tool' }), ...(painting ? { text: 'painting on it' } : {}) })) return null
    if (active === 'move' && d.selection) {
      const fill = actions.backgroundFill(d, layerId)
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
          d.display.setFloat({ dx, dy, fill })
          store.set({ draft: { kind: 'move', dx, dy } })
          actions.viewport.invalidate()
        },
        up: () => {
          void actions.moveSelectedPixels(layerId, dx, dy).finally(() => {
            d.display.setFloat(null)
            store.set({ draft: null })
            actions.viewport.invalidate()
          })
        },
      }
    }
    // Move tool over a guide (unlocked, shown): drag it; dropped off the canvas, it goes.
    const guideHit = active === 'move' && !store.state.lockGuides ? guideAt(d, start.x, start.y) : null
    if (guideHit) {
      let pos = guideHit.axis === 'h' ? Math.round(start.y) : Math.round(start.x)
      store.set({ guideDrag: { axis: guideHit.axis, pos, index: guideHit.index } })
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          pos = guideHit.axis === 'h' ? Math.round(p.y) : Math.round(p.x)
          store.set({ guideDrag: { axis: guideHit.axis, pos, index: guideHit.index } })
        },
        up: () => {
          store.set({ guideDrag: null })
          const size = guideHit.axis === 'h' ? d.snapshot.height : d.snapshot.width
          moveGuide(d, guideHit.axis, guideHit.index, pos < 0 || pos > size ? null : pos)
        },
      }
    }
    if (active === 'move') {
      let dx = 0
      let dy = 0
      const moving = d.selectedTop
      // Snap the moved layers' edges and centre onto guides and the canvas edges.
      const movingBounds = moving.map((id) => d.layers.find((n) => n.id === id)?.bounds).filter((b): b is NonNullable<typeof b> => !!b && b.w > 0 && b.h > 0)
      const mb = movingBounds.length
        ? (() => {
            const x = Math.min(...movingBounds.map((b) => b.x))
            const y = Math.min(...movingBounds.map((b) => b.y))
            return { x, y, w: Math.max(...movingBounds.map((b) => b.x + b.w)) - x, h: Math.max(...movingBounds.map((b) => b.y + b.h)) - y }
          })()
        : null
      const carried = [...new Set(moving.flatMap((id) => pixelSubtree(d.layers, id)))]
      const offset = (x: number, y: number) => {
        for (const id of carried) d.display.setOffset(id, x, y)
      }
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          dx = Math.round(p.x - start.x)
          dy = Math.round(p.y - start.y)
          if (mb) {
            dx += snapShift(d, 'x', [mb.x + dx, mb.x + mb.w / 2 + dx, mb.x + mb.w + dx])
            dy += snapShift(d, 'y', [mb.y + dy, mb.y + mb.h / 2 + dy, mb.y + mb.h + dy])
          }
          if (ev.shiftKey) {
            if (Math.abs(dx) > Math.abs(dy)) dy = 0
            else dx = 0
          }
          offset(dx, dy)
          actions.viewport.invalidate()
        },
        up: () => {
          if (dx === 0 && dy === 0) return
          void actions.translateLayer(moving, dx, dy, () => offset(0, 0)).finally(() => {
            offset(0, 0)
            actions.viewport.invalidate()
          })
        },
      }
    }
    if (active === 'brush' || active === 'eraser' || active === 'cloneStamp' || active === 'historyBrush' || active === 'healing' || active === 'spotHealing' || toning) {
      const toneSettings = store.state.tone
      const base = active === 'eraser' ? store.state.eraser : store.state.brush
      // Dodge / Burn use Exposure, Sponge Flow and Blur / Sharpen Strength as the stroke's strength.
      const strength = active === 'sponge' ? toneSettings.spongeFlow : active === 'blur' || active === 'sharpen' || active === 'smudge' ? store.state.focus[active] : toneSettings.exposure
      // Smudge dabs every 5 % of the size so the smear is smooth; its per-dab pick-up
      // rate Strength^(spacing / (size / 4)) keeps the smear as long per distance as at
      // the usual 25 % spacing.
      const smudgeSpacing = active === 'smudge' ? Math.max(1, base.size * 0.05) : 0
      const rate = active === 'smudge' ? strength ** (smudgeSpacing / (base.size * 0.25)) : strength
      const settings = toning ? { ...base, opacity: rate, flow: 1 } : base
      const onMask = d.maskTarget || !!d.channelTarget
      const fg = onMask && active === 'eraser' ? store.state.bg : store.state.fg
      // Clone Stamp: Aligned keeps the first stroke's offset until the next Option-click.
      let cloneOffset: readonly [number, number] | undefined
      // History Brush: a clone with no offset from the layer at the History source step.
      const history = active === 'historyBrush' ? d.historySourceId(layerId) : null
      if (history) cloneOffset = [0, 0]
      if (active === 'cloneStamp' || active === 'healing') {
        const src = store.state.cloneSource!
        cloneOffset = store.state.cloneAligned && store.state.cloneOffset ? store.state.cloneOffset : [Math.round(start.x - src.x), Math.round(start.y - src.y)]
        if (store.state.cloneAligned) store.set({ cloneOffset })
      }
      const tool = active === 'cloneStamp' ? ('clone' as const) : active === 'historyBrush' ? ('history' as const) : active === 'healing' ? ('heal' as const) : active === 'spotHealing' ? ('spot_heal' as const) : active
      // Spot Healing previews as Photoshop does: a translucent dark stroke.
      const styleTool = tool === 'sponge' ? toneSettings.sponge : tool === 'heal' || tool === 'history' ? ('clone' as const) : tool === 'spot_heal' ? ('brush' as const) : tool
      const toneRange = active === 'dodge' || active === 'burn' ? { toneRange: ['shadows', 'midtones', 'highlights'].indexOf(toneSettings.range) } : {}
      const spot = tool === 'spot_heal'
      const finger = active === 'smudge' && store.state.focus.finger
      // The brush tip's Angle / Roundness (Smudge keeps a round tip, as its worker pass does).
      const tip = active === 'smudge' || base.roundness >= 1 ? {} : { angle: base.angle, roundness: base.roundness }
      const style = { tool: styleTool, color: spot ? ([0, 0, 0] as const) : fg, size: settings.size, hardness: settings.hardness, ...tip, opacity: spot ? 0.5 : settings.opacity, flow: settings.flow, clip: null, target: onMask ? 'mask' : 'pixels', lockAlpha: !onMask && effectiveLocks(d.layers, layerId).transparent, ...(cloneOffset ? { cloneOffset } : {}), ...toneRange, ...(finger ? { finger } : {}), ...(history ? { cloneId: history.id } : {}) } as const
      // Spacing is a share of the tip's short axis, so a flat tip still draws a solid stroke.
      const path = active === 'smudge' ? new DabPath(settings.size, 0.05) : new DabPath(settings.size * ('roundness' in tip ? base.roundness : 1), base.spacing)
      d.display.beginStroke(style)
      const t0 = performance.now()
      meter.current.flush('idle')
      const feed = (samples: readonly PointerEvent[]) => {
        for (const s of samples) {
          const p = toDoc(d, canvas, s)
          d.display.addDabs(path.add(p.x, p.y))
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
        up: async () => {
          const rect = await d.display.endStroke()
          meter.current.flush(active === 'eraser' ? 'eraser' : 'brush')
          actions.viewport.invalidate()
          perf.span('stroke', 'gpu', performance.now() - t0, { dabs: path.all.length / 2 })
          if (!rect) return
          const { size, hardness, opacity, flow, clip } = style
          const source = history ? { source_step: history.step } : cloneOffset ? { source: { dx: cloneOffset[0], dy: cloneOffset[1] } } : {}
          const toneArgs = active === 'sponge' ? { mode: toneSettings.sponge } : active === 'dodge' || active === 'burn' ? { range: toneSettings.range } : {}
          actions.commitStroke(d, layerId, { tool, color: fg, size, hardness, ...tip, opacity: spot ? settings.opacity : opacity, flow, clip, dabs: path.all, ...source, ...toneArgs, ...(finger ? { finger } : {}) }, onMask)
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
        setPointer({ x: Math.floor(p.x), y: Math.floor(p.y) })
        const draft = store.state.draft
        if (draft?.kind === 'polygon' && draft.cursor) store.set({ draft: { ...draft, cursor: [p.x, p.y] } })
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
    window.addEventListener('pointercancel', up)
    canvas.addEventListener('pointerleave', leave)
    canvas.addEventListener('wheel', wheel, { passive: false })
    return () => {
      wrap.removeEventListener('pointerdown', down)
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
              {d.snapshot.name} @ {Math.round(d.view.zoom * 100)}% ({d.activeLayer?.name ?? '—'}, {d.quickMask ? 'Quick Mask/8' : d.maskTarget ? 'Layer Mask/8' : 'RGB/8'})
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
  const gpuAdapter = useApp((s) => s.gpuAdapter)
  const gpuError = useApp((s) => s.gpuError)
  return (
    <div className="start-screen">
      <div className="start-card">
        <div className="start-title">Dopame PS</div>
        <div className="start-sub">{gpuAdapter ? `WebGPU · ${gpuAdapter}` : gpuError ? `CPU display · ${gpuError}` : 'Starting…'}</div>
        <div className="start-actions">
          <button className="primary" onPointerUp={() => store.set({ dialog: 'new' })}>
            <Icon name="filePlus" size={15} /> New file
          </button>
          <button onPointerUp={() => void actions.openImage()}>
            <Icon name="folder" size={15} /> Open…
          </button>
        </div>
      </div>
    </div>
  )
}
