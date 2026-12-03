import { ownsPixels } from '../../model/layerTree.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import type { WarpGridChoice, WarpSession } from '../../state/slices/modal.ts'
import { op } from '../../model/ops.ts'
import { identityMesh, isIdentity, splitMesh, type WarpMesh, type WarpSplit } from '../../model/geometry/warp.ts'
import { regrid, styleMesh } from '../../model/geometry/warpFit.ts'
import { NO_WARP, type TextWarp } from '../../model/geometry/warpStyles.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'
import { notify } from '../../state/notify.ts'

export function beginWarp(): void {
  const doc = store.doc
  if (!doc) return
  if (store.state.transform) store.set({ transform: null })
  const layer = guardLayer(doc, {
    group: 'warp it',
    hidden: 'warp it',
    text: 'warping',
    mask: 'Warp on layer masks is not supported yet.',
    locks: { verb: 'warp it', refuse: ['pixels', 'position'] },
  })
  if (!layer) return
  if (!ownsPixels(layer)) {
    notify('refusal', 'Could not warp it because the target layer is an adjustment layer.')
    return
  }
  if (doc.selection) {
    notify('refusal', 'Warp transforms whole layers; deselect first.')
    return
  }
  if (layer.bounds.w <= 0 || layer.bounds.h <= 0) {
    notify('refusal', 'Could not use Warp because the layer is empty.')
    return
  }
  const box = { ...layer.bounds }
  const warp: WarpSession = {
    layerId: layer.id,
    box,
    grid: 'default',
    cols: 1,
    rows: 1,
    mesh: identityMesh(box, 1, 1),
    style: { ...NO_WARP },
    selected: null,
    split: null,
  }
  store.set({ warp, menu: null })
  preview(doc)
}

function set(next: WarpSession): void {
  const doc = store.doc
  if (!doc) return
  store.set({ warp: next })
  preview(doc)
}

export function updateWarp(mesh: WarpMesh, selected?: number | null): void {
  const warp = store.state.warp
  if (!warp) return
  const resized = mesh.cols !== warp.cols || mesh.rows !== warp.rows
  set({
    ...warp,
    mesh,
    cols: mesh.cols,
    rows: mesh.rows,
    grid: resized ? 'custom' : warp.grid,
    style: { ...warp.style, style: 'none' },
    selected: selected === undefined ? warp.selected : selected,
  })
}

export function setWarpStyle(patch: Partial<TextWarp>): void {
  const warp = store.state.warp
  if (!warp) return
  const style = { ...warp.style, ...patch }
  if (style.style === 'none') {
    set({ ...warp, style, cols: warp.mesh.cols, rows: warp.mesh.rows, grid: warp.mesh.cols !== warp.cols || warp.mesh.rows !== warp.rows ? 'custom' : warp.grid })
    return
  }
  set({ ...warp, style, mesh: styleMesh(style, warp.box, warp.cols, warp.rows).mesh, selected: null, split: null })
}

export function setWarpGrid(grid: WarpGridChoice, cols: number, rows: number): void {
  const warp = store.state.warp
  if (!warp) return
  const c = Math.max(1, Math.min(50, Math.round(cols)))
  const r = Math.max(1, Math.min(50, Math.round(rows)))
  const styled = warp.style.style !== 'none'
  const mesh = styled
    ? styleMesh(warp.style, warp.box, c, r).mesh
    : isIdentity(warp.mesh, warp.box)
      ? identityMesh(warp.box, c, r)
      : regrid(warp.mesh, c, r)
  set({ ...warp, grid, cols: c, rows: r, mesh, selected: null })
}

export function setWarpSplit(split: WarpSplit | null): void {
  const warp = store.state.warp
  if (!warp) return
  store.set({ warp: { ...warp, split: warp.split === split ? null : split } })
}

export function splitWarp(s: number, t: number): void {
  const warp = store.state.warp
  if (!warp || !warp.split) return
  const mesh = splitMesh(warp.mesh, warp.split, s, t)
  set({ ...warp, mesh, cols: mesh.cols, rows: mesh.rows, grid: 'custom', style: { ...warp.style, style: 'none' }, split: null, selected: null })
}

export function selectWarpAnchor(selected: number | null): void {
  const warp = store.state.warp
  if (!warp || warp.selected === selected) return
  store.set({ warp: { ...warp, selected } })
  viewport.invalidate()
}

function warpArgs(warp: WarpSession) {
  const m = warp.mesh
  const points = [...m.points]
  if (m.cols === 1 && m.rows === 1) return { points, box: warp.box }
  return { points, box: warp.box, cols: m.cols, rows: m.rows, us: [...m.us], vs: [...m.vs] }
}

function preview(doc: DocumentSession): void {
  const warp = store.state.warp
  if (!warp) return
  const m = warp.mesh
  const grid = m.cols * m.rows > 1 ? { cols: m.cols, rows: m.rows, us: m.us, vs: m.vs } : undefined
  const filter = { kind: 'warp' as const, radius: 1, points: [...m.points], box: warp.box, canvas: { w: doc.snapshot.width, h: doc.snapshot.height }, ...(grid ? { grid } : {}) }
  const identity = isIdentity(m, warp.box)
  doc.display.setFilter(identity ? null : warp.layerId, identity ? null : filter)
  viewport.invalidate()
}

function clear(doc: DocumentSession): void {
  doc.display.setFilter(null, null)
  viewport.invalidate()
}

export function cancelWarp(): void {
  const doc = store.doc
  store.set({ warp: null })
  if (doc) clear(doc)
}

export function commitWarp(): void {
  const doc = store.doc
  const warp = store.state.warp
  if (!doc || !warp) return
  store.set({ warp: null })
  if (isIdentity(warp.mesh, warp.box)) return clear(doc)
  const verify = store.state.hud ? doc.display.readFilterPreview() : Promise.resolve(null)
  void guarded(async () => {
    const shown = await verify
    await doc.commit('Warp', [op('layer.warp', warp.layerId, warpArgs(warp))], { onApply: () => clear(doc) })
    if (shown) await doc.verifyPreview(warp.layerId, 'Warp', shown)
  }).finally(() => clear(doc))
}
