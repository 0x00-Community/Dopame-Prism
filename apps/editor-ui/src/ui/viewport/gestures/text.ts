import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { bounds as textBounds, knownLayout } from '../../../paint/text.ts'
import { toDoc, type Gesture } from '../input.ts'
import { typeLayerAt } from '../../../model/layerTree.ts'
import type { GestureContext } from './context.ts'
import type { LayerNode, Rect, Subpath, TextPath } from '../../../model/types.ts'
import { pathOf } from '../../../model/paths.ts'
import { dragMarker, hitMarker, shapeSubpaths, typePathTarget, type TypePathHit } from '../../../model/geometry/textPath.ts'
import type { DocumentSession } from '../../../session/session.ts'

function glyphBox(n: LayerNode): Rect | null {
  if (!n.text) return null
  if (n.text.box || knownLayout(n.text) || n.bounds.w <= 0 || n.bounds.h <= 0) return textBounds(n.text)
  return n.bounds
}

function typePathGroups(d: DocumentSession): Subpath[][] {
  const groups: Subpath[][] = []
  const chosen = pathOf(d.snapshot.paths, store.state.activePath, d.activeLayerId)
  if (chosen && !chosen.type_path) groups.push([...chosen.subpaths])
  const layer = d.activeLayer
  if (layer?.shape) groups.push(shapeSubpaths(layer.shape))
  const mask = layer ? d.snapshot.paths?.find((p) => p.vector_mask === layer.id) : undefined
  if (mask && mask.id !== chosen?.id) groups.push([...mask.subpaths])
  return groups
}

export function typePathAt(d: DocumentSession, x: number, y: number, vertical: boolean): TypePathHit | null {
  if (store.state.textEdit) return null
  return typePathTarget(typePathGroups(d), x, y, 4 / d.view.zoom, !vertical)
}

export function typePathMarker(ctx: GestureContext): Gesture | null {
  const { d, canvas, start } = ctx
  const layer = d.activeLayer
  const spec = layer?.text
  if (!layer || !spec?.path || spec.path.mode !== 'on' || store.state.textEdit) return null
  const which = hitMarker(spec.path, start.x, start.y, 6 / d.view.zoom)
  if (!which) return null
  const path = spec.path
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      actions.previewTypePath(layer.id, { ...spec, path: dragMarker(path, which, p.x, p.y, 8 / d.view.zoom) })
    },
    up: () => actions.commitTypePath(which === 'start' ? 'Move Type Start' : 'Move Type End'),
  }
}

export function typeTool(ctx: GestureContext, mask = false, vertical = false): Gesture | null {
  const { d, start, canvas } = ctx
  const edit = store.state.textEdit
  if (edit) {
    const b = textBounds(edit.spec)
    if (start.x >= b.x && start.x <= b.x + b.w && start.y >= b.y && start.y <= b.y + b.h) return null
    actions.commitText()
    return null
  }
  const hit = mask ? null : typeLayerAt(d.layers, start.x, start.y, glyphBox)
  if (hit) {
    actions.editTextLayer(hit.id)
    return null
  }
  const target = typePathAt(d, start.x, start.y, vertical)
  if (target) {
    const path: TextPath =
      target.mode === 'on' ? { mode: 'on', subpaths: [target.subpath], start: Math.round(target.s * 100) / 100, flip: false } : { mode: 'in', subpaths: target.subpaths }
    actions.beginText(start.x, start.y, undefined, mask, vertical, path)
    return null
  }
  let box: { x: number; y: number; w: number; h: number } | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      const x = Math.round(Math.min(start.x, p.x))
      const y = Math.round(Math.min(start.y, p.y))
      const w = Math.round(Math.abs(p.x - start.x))
      const h = Math.round(Math.abs(p.y - start.y))
      box = Math.max(w, h) * d.view.zoom >= 4 ? { x, y, w, h } : null
      store.set({ draft: box ? { kind: 'rect', ...box } : null })
    },
    up: () => {
      store.set({ draft: null })
      if (box && box.w >= 2 && box.h >= 2) actions.beginText(box.x, box.y, { w: box.w, h: box.h }, mask, vertical)
      else actions.beginText(start.x, start.y, undefined, mask, vertical)
    },
  }
}
