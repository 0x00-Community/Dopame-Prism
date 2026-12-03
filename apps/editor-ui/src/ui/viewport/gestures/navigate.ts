import * as actions from '../../../actions/index.ts'
import { store, type AppState } from '../../../state/store.ts'
import { HANDLES, handlePoint, inside, scaleBy, centre, corners } from '../../../model/geometry/affine.ts'
import { dragQuad, insideQuad, moveQuad, quadCentre, quadHandle, rotateQuad, type Quad, type QuadMode } from '../../../model/geometry/projective.ts'
import { anchors, dragNode, dragSurface, meshInverse, shownHandles } from '../../../model/geometry/warp.ts'
import { bendAfterDrag, bendHandle } from '../../../model/geometry/warpFit.ts'
import { pinAngle } from '../../../model/geometry/puppetMesh.ts'
import { PIN_RING } from '../../overlays/puppet.tsx'
import { irisHit, irisLocal, tiltAxes, tiltHit } from '../../../model/geometry/tiltShift.ts'
import type { IrisBlur, TiltShift } from '../../../model/types.ts'
import { toDoc, type Gesture } from '../input.ts'
import { degrees, percent, showHud, signedPx } from '../../overlays/hud.tsx'
import type { GestureContext } from './context.ts'

export function pan(ctx: GestureContext): Gesture {
  const { e } = ctx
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

export function rotateViewGesture(ctx: GestureContext): Gesture {
  const { d, canvas, e } = ctx
  const box = canvas.getBoundingClientRect()
  const cx = box.left + box.width / 2
  const cy = box.top + box.height / 2
  const from = Math.atan2(e.clientY - cy, e.clientX - cx)
  const base = d.view.rotation
  return {
    move: (ev) => {
      const now = Math.atan2(ev.clientY - cy, ev.clientX - cx)
      let deg = base + ((now - from) * 180) / Math.PI
      if (ev.shiftKey) deg = Math.round(deg / 15) * 15
      actions.setRotation(deg, d)
    },
    up: () => undefined,
  }
}

export function tiltShiftGesture(ctx: GestureContext, t: TiltShift): Gesture | null {
  const { d, canvas, start } = ctx
  const part = tiltHit(t, start.x, start.y, d.view.zoom)
  if (!part) return null
  const { n } = tiltAxes(t)
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      if (part === 'centre') actions.updateTiltShift({ x: t.x + p.x - start.x, y: t.y + p.y - start.y }, false)
      else if (part === 'rotate') actions.updateTiltShift({ angle: (Math.atan2(p.y - t.y, p.x - t.x) * 180) / Math.PI }, false)
      else {
        const dist = Math.abs((p.x - t.x) * n[0] + (p.y - t.y) * n[1])
        if (part === 'focus') actions.updateTiltShift({ focus: Math.max(0, dist * 2) }, false)
        else actions.updateTiltShift({ transition: Math.max(1, dist - t.focus / 2) }, false)
      }
    },
    up: () => actions.previewTiltShift(),
  }
}

export function fieldBlurGesture(ctx: GestureContext, f: NonNullable<AppState['fieldBlur']>): Gesture | null {
  const { e, d, canvas, start } = ctx
  const zoom = d.view.zoom
  const hit = f.pins.findIndex((p) => Math.hypot((p.x - start.x) * zoom, (p.y - start.y) * zoom) <= 10)
  if (hit >= 0 && e.altKey) {
    actions.removeFieldPin(hit)
    return null
  }
  if (hit < 0) {
    actions.addFieldPin(start.x, start.y)
    return null
  }
  actions.selectFieldPin(hit)
  const pin = f.pins[hit]!
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      actions.moveFieldPin(hit, pin.x + p.x - start.x, pin.y + p.y - start.y, false)
    },
    up: (ev) => {
      const p = toDoc(d, canvas, ev)
      actions.moveFieldPin(hit, pin.x + p.x - start.x, pin.y + p.y - start.y, true)
    },
  }
}

export function puppetGesture(ctx: GestureContext, puppet: NonNullable<AppState['puppet']>): Gesture | null {
  const { e, d, canvas, start } = ctx
  const zoom = d.view.zoom
  const dist = (p: { x: number; y: number }) => Math.hypot((p.x - start.x) * zoom, (p.y - start.y) * zoom)
  const hit = puppet.pins.findIndex((p) => dist(p) <= 8)
  if (hit >= 0 && e.altKey) {
    actions.removePuppetPin(hit)
    return null
  }
  const sel = puppet.selected === null ? undefined : puppet.pins[puppet.selected]
  if (hit < 0 && e.altKey && sel && dist(sel) <= PIN_RING) {
    const index = puppet.selected!
    const def = actions.puppetDeformed(puppet)
    const angle0 = def ? pinAngle(def.mesh, def, sel) : (sel.angle ?? 0)
    const a0 = Math.atan2(start.y - sel.y, start.x - sel.x)
    return {
      move: (ev) => {
        const p = toDoc(d, canvas, ev)
        let angle = angle0 + Math.atan2(p.y - sel.y, p.x - sel.x) - a0
        angle = Math.atan2(Math.sin(angle), Math.cos(angle))
        actions.setPuppetPinAngle(index, angle)
        showHud([degrees(angle)], ev)
      },
      up: () => undefined,
    }
  }
  if (hit < 0) {
    actions.addPuppetPin(start.x, start.y)
    return null
  }
  actions.selectPuppetPin(hit)
  const pin = puppet.pins[hit]!
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      actions.movePuppetPin(hit, pin.x + p.x - start.x, pin.y + p.y - start.y)
    },
    up: () => undefined,
  }
}

export function irisGesture(ctx: GestureContext, i: IrisBlur): Gesture | null {
  const { d, canvas, start } = ctx
  const part = irisHit(i, start.x, start.y, d.view.zoom)
  if (!part) return null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      if (part === 'centre') return actions.updateIrisBlur({ x: i.x + p.x - start.x, y: i.y + p.y - start.y }, false)
      if (part === 'rotate') return actions.updateIrisBlur({ angle: (Math.atan2(p.y - i.y, p.x - i.x) * 180) / Math.PI }, false)
      const [u, v] = irisLocal(i, p.x, p.y)
      if (part === 'rx') return actions.updateIrisBlur({ rx: Math.max(4, Math.abs(u)) }, false)
      if (part === 'ry') return actions.updateIrisBlur({ ry: Math.max(4, Math.abs(v)) }, false)
      const e = Math.hypot(u / i.rx, v / i.ry)
      actions.updateIrisBlur({ focus: Math.min(0.95, Math.max(0, e)) }, false)
    },
    up: () => actions.previewIrisBlur(),
  }
}

export function warpGesture(ctx: GestureContext, warp: NonNullable<AppState['warp']>): Gesture | null {
  const { d, canvas, start } = ctx
  const zoom = d.view.zoom
  const near = (x: number, y: number) => Math.hypot((x - start.x) * zoom, (y - start.y) * zoom) <= 8
  const mesh = warp.mesh
  if (warp.split) {
    const hit = meshInverse(mesh, start.x, start.y)
    if (hit) actions.splitWarp(hit[0], hit[1])
    return null
  }
  if (warp.style.style !== 'none') {
    const [hx, hy] = bendHandle(mesh, warp.style)
    if (near(hx, hy)) {
      const bend0 = warp.style.bend
      return {
        move: (ev) => {
          const p = toDoc(d, canvas, ev)
          const bend = bendAfterDrag(warp.style, warp.box, bend0, p.x - start.x, p.y - start.y)
          actions.setWarpStyle({ bend })
          showHud([`Bend: ${Math.round(bend * 100)}%`], ev)
        },
        up: () => undefined,
      }
    }
  }
  const at = (k: number) => [mesh.points[k * 2]!, mesh.points[k * 2 + 1]!] as const
  const custom = warp.style.style === 'none'
  const handle = custom ? shownHandles(mesh, warp.selected).find(([h]) => near(...at(h))) : undefined
  const anchor = custom ? anchors(mesh).find((a) => near(...at(a))) : undefined
  const node = handle?.[0] ?? anchor
  if (node !== undefined) {
    if (anchor !== undefined && handle === undefined) actions.selectWarpAnchor(anchor)
    return {
      move: (ev) => {
        const p = toDoc(d, canvas, ev)
        actions.updateWarp(dragNode(mesh, node, p.x - start.x, p.y - start.y))
      },
      up: () => undefined,
    }
  }
  const hit = meshInverse(mesh, start.x, start.y)
  if (!hit) return null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      actions.updateWarp(dragSurface(mesh, hit[0], hit[1], p.x - start.x, p.y - start.y), null)
    },
    up: () => undefined,
  }
}

export function transformGesture(ctx: GestureContext, transform: NonNullable<AppState['transform']>): Gesture {
  const { e, d, canvas, start } = ctx
  const zoom = d.view.zoom
  const handle = HANDLES.find((h) => {
    const [hx, hy] = transform.quad ? quadHandle(transform.quad, h) : handlePoint(transform, h)
    return Math.hypot((hx - start.x) * zoom, (hy - start.y) * zoom) <= 8
  })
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
          showHud([`ΔX: ${signedPx(p.x - start.x)}`, `ΔY: ${signedPx(p.y - start.y)}`], ev)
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
        showHud([degrees(angle)], ev)
      },
      up: () => undefined,
    }
  }
  if (handle) {
    return {
      move: (ev) => {
        const p = toDoc(d, canvas, ev)
        const next = scaleBy(transform, handle, p.x, p.y, ev.shiftKey)
        actions.updateTransform(next)
        showHud([`W: ${percent(next.sx)}`, `H: ${percent(next.sy)}`], ev)
      },
      up: () => undefined,
    }
  }
  if (inside(transform, start.x, start.y)) {
    return {
      move: (ev) => {
        const p = toDoc(d, canvas, ev)
        actions.updateTransform({ ...transform, tx: transform.tx + p.x - start.x, ty: transform.ty + p.y - start.y })
        showHud([`ΔX: ${signedPx(p.x - start.x)}`, `ΔY: ${signedPx(p.y - start.y)}`], ev)
      },
      up: () => undefined,
    }
  }
  if (transform.contentAware) return { move: () => undefined, up: () => undefined }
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
      showHud([degrees(angle)], ev)
    },
    up: () => undefined,
  }
}

export function zoomClick(ctx: GestureContext): null {
  const { e, start } = ctx
  actions.zoomAt(e.altKey !== store.state.zoomOut ? 0.5 : 2, start.cssX, start.cssY)
  return null
}
