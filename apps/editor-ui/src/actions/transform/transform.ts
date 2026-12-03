import { recordStep } from '../../state/presets/macroStore.ts'
import { intersect } from '../../model/rect.ts'
import { corners, forward, invert, type Affine, type TransformParts } from '../../model/geometry/affine.ts'
import { displayInverse, homography, isAffine, quadCentre, rectQuad, rotateQuad, toAffine, type Homography, type Quad, type QuadMode } from '../../model/geometry/projective.ts'
import { carriedIds, contentBounds, isGroup, ownsPixels, pixelSubtree } from '../../model/layerTree.ts'
import { scaleText } from '../../model/textRuns.ts'
import { textUpdates } from '../paint/text.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { LayerNode, LockName, Rect } from '../../model/types.ts'
import type { ContentAwareScale } from '../../state/slices/modal.ts'
import { guarded, backgroundFill, lockRefusal } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'
import { notify } from '../../state/notify.ts'

let lastTransform: { readonly matrix: readonly number[]; readonly label: string } | null = null

export function canTransformAgain(): boolean {
  return lastTransform !== null
}

export function transformAgain(duplicate = false): void {
  const doc = store.doc
  const last = lastTransform
  if (!doc || !last) return
  const layer = guardLayer(doc, { group: 'transform it', locks: { verb: 'transform it', refuse: ['position'] } })
  if (!layer || !ownsPixels(layer)) return
  const transform = (id: string) => op('layer.transform', id, { matrix: [...last.matrix], resample: 'bicubic' })
  if (!duplicate) {
    const ids = doc.withLinked(doc.selectedTop).filter((id) => {
      const n = doc.layers.find((l) => l.id === id)
      return !!n && ownsPixels(n) && !n.locks?.position && !n.locks?.all
    })
    void guarded(() => doc.commit('Transform Again', (ids.length ? ids : [layer.id]).map(transform)))
    return
  }
  void guarded(async () => {
    const receipt = await doc.commit('Duplicate and Transform Again', [op('layer.duplicate', layer.id, { name: `${layer.name} copy` })])
    const made = receipt?.affected.created.find((id) => doc.layers.some((n) => n.id === id && n.parent_id === layer.parent_id && n.name === `${layer.name} copy`)) ?? receipt?.affected.created[0]
    if (!made) return
    await doc.commit('Duplicate and Transform Again', [transform(made)], { amend: true })
    doc.setActive(made)
  })
}

type TransformPreset = 'cw90' | 'ccw90' | '180' | 'flip_h' | 'flip_v'

const TURNS: Readonly<Record<'cw90' | 'ccw90' | '180', number>> = { cw90: Math.PI / 2, ccw90: -Math.PI / 2, '180': Math.PI }

function presetOnSession(kind: TransformPreset): void {
  const live = store.state.transform
  if (!live) return
  if (live.quad) {
    const [cx, cy] = quadCentre(live.quad)
    const map = ([x, y]: readonly [number, number]): [number, number] =>
      kind === 'flip_h' ? [2 * cx - x, y] : kind === 'flip_v' ? [x, 2 * cy - y] : [x, y]
    updateQuad(kind === 'flip_h' || kind === 'flip_v' ? (live.quad.map(map) as unknown as Quad) : rotateQuad(live.quad, TURNS[kind]))
    return
  }
  if (kind === 'flip_h') updateTransform({ ...live, sx: -live.sx })
  else if (kind === 'flip_v') updateTransform({ ...live, sy: -live.sy })
  else updateTransform({ ...live, angle: live.angle + TURNS[kind] })
}

export function transformPreset(kind: TransformPreset): void {
  const doc = store.doc
  if (!doc) return
  if (store.state.transform) return presetOnSession(kind)
  const refuse: LockName[] = doc.selection ? ['pixels', 'position', 'transparent'] : ['position']
  const layer = guardLayer(doc, { group: 'transform it', locks: { verb: 'transform it', refuse } })
  if (!layer || !ownsPixels(layer)) return
  const b = doc.selection && !layer.shape ? intersect(doc.selection, layer.bounds) : contentBounds(layer)
  if (b.w <= 0 || b.h <= 0) return
  const sx = 2 * b.x + b.w
  const sy = 2 * b.y + b.h
  const matrices = {
    flip_h: [-1, 0, 0, 1, sx, 0],
    flip_v: [1, 0, 0, -1, 0, sy],
    '180': [-1, 0, 0, -1, sx, sy],
    cw90: [0, 1, -1, 0, Math.round((sx + sy) / 2), Math.round((sy - sx) / 2)],
    ccw90: [0, -1, 1, 0, Math.round((sx - sy) / 2), Math.round((sx + sy) / 2)],
  } as const
  const labels = { flip_h: 'Flip Horizontal', flip_v: 'Flip Vertical', '180': 'Rotate 180°', cw90: 'Rotate 90° Clockwise', ccw90: 'Rotate 90° Counter Clockwise' }
  const fill = doc.selection ? backgroundFill(doc, layer.id) : null
  if (!fill) lastTransform = { matrix: [...matrices[kind]], label: labels[kind] }
  void guarded(() => doc.commit(labels[kind], [op('layer.transform', layer.id, { matrix: [...matrices[kind]], resample: 'nearest', ...(fill ? { fill } : {}) })]))
}

function beginGroupTransform(doc: DocumentSession, group: LayerNode): void {
  if (doc.selection) {
    notify('refusal', 'Free Transform on a group transforms its whole layers; deselect first.')
    return
  }
  const children = pixelSubtree(doc.layers, group.id)
    .map((id) => doc.layers.find((n) => n.id === id))
    .filter((n): n is LayerNode => !!n && ownsPixels(n))
    .filter((n) => {
      const b = contentBounds(n)
      return b.w > 0 && b.h > 0
    })
  if (children.length === 0) {
    notify('refusal', 'Could not use Free Transform because the group has no visible content.')
    return
  }
  if (children.some((n) => lockRefusal(doc, n.id, ['position']))) {
    notify('refusal', 'Could not transform the group because a layer in it is locked.')
    return
  }
  const bounds = children.map(contentBounds).reduce((u, b) => {
    const x = Math.min(u.x, b.x)
    const y = Math.min(u.y, b.y)
    return { x, y, w: Math.max(u.x + u.w, b.x + b.w) - x, h: Math.max(u.y + u.h, b.y + b.h) - y }
  })
  const [first, ...rest] = children.map((n) => n.id)
  store.set({ transform: { layerId: first!, ...(rest.length ? { also: rest } : {}), bounds, sx: 1, sy: 1, angle: 0, tx: 0, ty: 0 }, menu: null })
  viewport.invalidate()
}

export function beginTransform(): void {
  const doc = store.doc
  if (!doc) return
  const active = doc.activeLayer
  if (active && isGroup(active) && !doc.maskTarget && !doc.channelTarget) return beginGroupTransform(doc, active)
  const refuse: LockName[] = doc.selection ? ['pixels', 'position', 'transparent'] : ['position']
  const layer = guardLayer(doc, { group: 'transform it', locks: { verb: 'transform it', refuse } })
  if (!layer) return
  if (!ownsPixels(layer)) {
    notify('refusal', 'Could not transform it because the target layer is an adjustment layer.')
    return
  }
  const whole = contentBounds(layer)
  if (whole.w <= 0 || whole.h <= 0) {
    notify('refusal', 'Could not use Free Transform because the layer is empty.')
    return
  }
  const sel = doc.selection && !layer.shape ? doc.selection : null
  const also = sel
    ? []
    : doc.withLinked(doc.selectedTop).filter((id) => {
        const n = doc.layers.find((l) => l.id === id)
        if (!n || id === layer.id || !ownsPixels(n) || n.locks?.position || n.locks?.all) return false
        const b = contentBounds(n)
        return b.w > 0 && b.h > 0
      })
  let bounds = sel ? intersect(sel, layer.bounds) : { ...whole }
  for (const id of also) {
    const b = contentBounds(doc.layers.find((l) => l.id === id)!)
    const x = Math.min(bounds.x, b.x)
    const y = Math.min(bounds.y, b.y)
    bounds = { x, y, w: Math.max(bounds.x + bounds.w, b.x + b.w) - x, h: Math.max(bounds.y + bounds.h, b.y + b.h) - y }
  }
  if (bounds.w <= 0 || bounds.h <= 0) {
    notify('refusal', 'Could not complete the Free Transform command because the selected area is empty.')
    return
  }
  store.set({ transform: { layerId: layer.id, ...(also.length ? { also } : {}), bounds, sx: 1, sy: 1, angle: 0, tx: 0, ty: 0, ...(sel ? { selection: true } : {}) }, menu: null })
  if (sel) doc.display.setFloat({ dx: 0, dy: 0, fill: backgroundFill(doc, layer.id), inverse: [1, 0, 0, 1, 0, 0] })
  viewport.invalidate()
}

export function beginContentAwareScale(): void {
  const doc = store.doc
  if (!doc) return
  if (doc.selection) {
    notify('refusal', 'Content-Aware Scale works on whole layers; deselect first.')
    return
  }
  const layer = doc.activeLayer
  if (!layer || layer.kind !== 'raster') {
    notify('refusal', 'Content-Aware Scale needs a pixel layer.')
    return
  }
  beginTransform()
  const current = store.state.transform
  if (current) store.set({ transform: { ...current, contentAware: { amount: 100, protect: null, skin: false } } })
}

export function setContentAwareScale(patch: Partial<ContentAwareScale>): void {
  const current = store.state.transform
  if (!current?.contentAware) return
  store.set({ transform: { ...current, contentAware: { ...current.contentAware, ...patch } } })
}

function contentAwareArgs(box: Rect, target: Rect, ca: ContentAwareScale) {
  const amount = Math.max(0, Math.min(100, Math.round(ca.amount)))
  return {
    box,
    target,
    ...(amount !== 100 ? { amount } : {}),
    ...(ca.protect ? { protect: { channel_id: ca.protect } } : {}),
    ...(ca.skin ? { skin: true } : {}),
  }
}

export function beginTransformSelection(): void {
  const doc = store.doc
  const sel = doc?.selection
  if (!doc || !sel || doc.quickMask) return
  store.set({ transform: { layerId: '', bounds: { ...sel }, sx: 1, sy: 1, angle: 0, tx: 0, ty: 0, outline: true }, menu: null })
  viewport.invalidate()
}

function targets(t: { readonly layerId: string; readonly also?: readonly string[] }): string[] {
  return [t.layerId, ...(t.also ?? [])]
}

function clearTransformPreview(doc: DocumentSession, current: { readonly layerId: string; readonly also?: readonly string[]; readonly selection?: boolean; readonly outline?: boolean }): void {
  if (current.outline) return
  if (current.selection) doc.display.setFloat(null)
  else for (const id of carriedIds(doc.layers, targets(current))) doc.display.setTransform(id, null)
}

type TransformState = NonNullable<typeof store.state.transform>

export function transformHomography(t: TransformState): Homography | null {
  if (t.quad) return homography(rectQuad(t.bounds), t.quad)
  const m = forward(t)
  return [m[0], m[2], m[4], m[1], m[3], m[5], 0, 0, 1]
}

export function transformAffine(t: TransformState): Affine | null {
  if (!t.quad) return forward(t)
  const h = transformHomography(t)
  return h && isAffine(h) ? toAffine(h) : null
}

function previewTransform(doc: DocumentSession, next: TransformState): void {
  if (next.outline) return
  const affine = transformAffine(next)
  if (next.selection) {
    const inverse = affine ? invert(affine) : null
    if (inverse) doc.display.setFloat({ dx: 0, dy: 0, fill: backgroundFill(doc, next.layerId), inverse })
    return
  }
  const h = transformHomography(next)
  const inverse = h ? displayInverse(h) : null
  if (!inverse) return
  for (const id of carriedIds(doc.layers, targets(next))) doc.display.setTransform(id, isAffine(h!) ? inverse.slice(0, 6) : inverse, true)
}

export function updateTransform(parts: TransformParts): void {
  const doc = store.doc
  const current = store.state.transform
  if (!doc || !current) return
  const next = { ...current, ...parts, layerId: current.layerId }
  store.set({ transform: next })
  previewTransform(doc, next)
  viewport.invalidate()
}

export function updateQuad(quad: Quad): void {
  const doc = store.doc
  const current = store.state.transform
  if (!doc || !current) return
  const next = { ...current, quad }
  if (!transformHomography(next)) return
  store.set({ transform: next })
  previewTransform(doc, next)
  viewport.invalidate()
}

export function transformMode(mode: QuadMode | null): void {
  if (!store.state.transform) beginTransform()
  const current = store.state.transform
  if (!current) return
  if (mode && mode !== 'skew' && (current.selection || current.outline)) {
    notify('refusal', 'Distort and Perspective transform whole layers; deselect first.')
    return
  }
  const { mode: _old, ...rest } = current
  store.set({ transform: mode ? { ...rest, mode } : rest })
  viewport.invalidate()
}

export function cancelTransform(): void {
  const doc = store.doc
  const current = store.state.transform
  store.set({ transform: null })
  if (doc && current) clearTransformPreview(doc, current)
  viewport.invalidate()
}

export function commitTransform(): void {
  const doc = store.doc
  const current = store.state.transform
  if (!doc || !current) return
  store.set({ transform: null })
  const h = transformHomography(current)
  const affine = transformAffine(current)
  const m = affine ?? [1, 0, 0, 1, 0, 0]
  const identity = !h || (!!affine && m.every((v, i) => Math.abs(v - [1, 0, 0, 1, 0, 0][i]!) < 1e-9))
  if (identity) {
    clearTransformPreview(doc, current)
    viewport.invalidate()
    return
  }
  const ca = current.contentAware
  if (ca) {
    const pts = corners(current)
    const xs = pts.map((p) => p[0])
    const ys = pts.map((p) => p[1])
    const x = Math.round(Math.min(...xs))
    const y = Math.round(Math.min(...ys))
    const target = { x, y, w: Math.max(1, Math.round(Math.max(...xs)) - x), h: Math.max(1, Math.round(Math.max(...ys)) - y) }
    store.set({ status: 'Content-Aware Scale…' })
    void guarded(() =>
      doc.commit('Content-Aware Scale', [op('layer.content_aware_scale', current.layerId, contentAwareArgs(current.bounds, target, ca))], {
        onApply: () => clearTransformPreview(doc, current),
      }),
    ).finally(() => {
      clearTransformPreview(doc, current)
      store.set({ status: '' })
      viewport.invalidate()
    })
    return
  }
  if (current.outline) {
    void guarded(() => doc.commit('Transform Selection', [op('selection.transform', '', { matrix: [...m], resample: 'bilinear' })])).finally(() => viewport.invalidate())
    return
  }
  const fill = current.selection ? backgroundFill(doc, current.layerId) : null
  const matrix = affine ? [...m] : [...h!]
  const label = current.mode === 'skew' ? 'Skew' : current.mode === 'distort' ? 'Distort' : current.mode === 'perspective' ? 'Perspective' : 'Free Transform'
  if (!current.selection) lastTransform = { matrix, label }
  if (!current.selection) {
    const c: [number, number] = [current.bounds.x + current.bounds.w / 2, current.bounds.y + current.bounds.h / 2]
    recordStep(label, { kind: 'transform', label, matrix: aboutPoint(matrix, c, -1) })
  }
  const texts = targets(current).flatMap((id) => {
    const node = doc.layers.find((n) => n.id === id)
    return node?.kind === 'text' && node.text ? [{ node, spec: affine ? scaleText(node.text, m) : null }] : []
  })
  const refused = texts.find((t) => !t.spec)
  if (refused) {
    clearTransformPreview(doc, current)
    viewport.invalidate()
    notify('refusal', `Could not transform the type layer "${refused.node.name}": type layers can only be moved and scaled proportionally; rasterize it to rotate, skew or distort.`)
    return
  }
  const textIds = new Set(texts.map((t) => t.node.id))
  void guarded(async () => {
    const typed = await textUpdates(texts.map((t) => ({ id: t.node.id, spec: t.spec! })))
    const ops = [
      ...targets(current)
        .filter((id) => !textIds.has(id))
        .map((id) => op('layer.transform', id, { matrix, resample: 'bicubic', ...(fill ? { fill } : {}) })),
      ...typed.ops,
    ]
    await doc.commit(label, ops, { ...(typed.bin ? { bin: typed.bin } : {}), onApply: () => clearTransformPreview(doc, current) })
  }).finally(() => {
    clearTransformPreview(doc, current)
    viewport.invalidate()
  })
}

function full3(m: readonly number[]): number[] {
  return m.length === 6 ? [m[0]!, m[2]!, m[4]!, m[1]!, m[3]!, m[5]!, 0, 0, 1] : [...m]
}

function mul3(a: readonly number[], b: readonly number[]): number[] {
  const out: number[] = []
  for (let r = 0; r < 3; r++) for (let c = 0; c < 3; c++) out.push(a[r * 3]! * b[c]! + a[r * 3 + 1]! * b[3 + c]! + a[r * 3 + 2]! * b[6 + c]!)
  return out
}

function aboutPoint(matrix: readonly number[], c: readonly [number, number], sign: 1 | -1): number[] {
  const to = [1, 0, sign * c[0], 0, 1, sign * c[1], 0, 0, 1]
  const back = [1, 0, -sign * c[0], 0, 1, -sign * c[1], 0, 0, 1]
  return mul3(mul3(to, full3(matrix)), back)
}

export function transformActiveLayer(label: string, matrix: readonly number[], doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const layer = guardLayer(doc, { group: 'transform it', locks: { verb: 'transform it', refuse: ['position'] } })
  if (!layer) return
  const b = contentBounds(layer)
  const h = aboutPoint(matrix, [b.x + b.w / 2, b.y + b.h / 2], 1)
  const affine = Math.abs(h[6]!) < 1e-12 && Math.abs(h[7]!) < 1e-12 && Math.abs(h[8]! - 1) < 1e-12
  const at = affine ? [h[0]!, h[3]!, h[1]!, h[4]!, h[2]!, h[5]!] : h
  void guarded(() => doc.commit(label, [op('layer.transform', layer.id, { matrix: at, resample: 'bicubic' })])).finally(() => viewport.invalidate())
}

export function straightenLayer(): void {
  const doc = store.doc
  const r = store.state.ruler
  if (!doc || !r) return
  const layer = guardLayer(doc, { group: 'straighten it', locks: { verb: 'straighten it', refuse: ['position'] } })
  if (!layer || !ownsPixels(layer)) return
  const a = Math.atan2(r.y1 - r.y0, r.x1 - r.x0)
  const phi = Math.round(a / (Math.PI / 2)) * (Math.PI / 2) - a
  if (Math.abs(phi) < 1e-6) return
  const cx = doc.snapshot.width / 2
  const cy = doc.snapshot.height / 2
  const c = Math.cos(phi)
  const s = Math.sin(phi)
  const matrix = [c, s, -s, c, cx - (c * cx - s * cy), cy - (s * cx + c * cy)]
  store.set({ ruler: null })
  void guarded(() => doc.commit('Straighten Layer', [op('layer.transform', layer.id, { matrix, resample: 'bicubic' })])).finally(() => viewport.invalidate())
}
