import { store } from '../../state/store.ts'
import type { PuppetSession } from '../../state/slices/modal.ts'
import { op } from '../../model/ops.ts'
import { PUPPET_DEFAULTS, type Pin, type PuppetSettings } from '../../model/geometry/puppet.ts'
import { buildPuppetMesh, deformMesh, mapOnMesh, meshField, type Coverage, type PuppetMesh } from '../../model/geometry/puppetMesh.ts'
import { guardLayer } from '../core/guard.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { notify } from '../../state/notify.ts'
import { patchDocUi } from '../../state/docUi.ts'

const COVER_MAX = 1024
const PREVIEW_NODES = 257
const COMMIT_CELL = 2
const COMMIT_MAX_NODES = 2049

const meshes = new WeakMap<Coverage, { readonly key: string; readonly mesh: PuppetMesh | null }>()

export function puppetMesh(p: Pick<PuppetSession, 'cover' | 'settings'>): PuppetMesh | null {
  if (!p.cover) return null
  const key = `${p.settings.density}|${p.settings.expansion}`
  const built = meshes.get(p.cover)
  if (built?.key === key) return built.mesh
  const mesh = buildPuppetMesh(p.cover, p.settings)
  meshes.set(p.cover, { key, mesh })
  return mesh
}

export function puppetDeformed(p: PuppetSession): { mesh: PuppetMesh; x: Float64Array; y: Float64Array } | null {
  const mesh = puppetMesh(p)
  if (!mesh) return null
  return { mesh, ...deformMesh(mesh, p.pins, p.settings) }
}

function moved(p: PuppetSession): boolean {
  return p.pins.some((pin) => pin.x !== pin.sx || pin.y !== pin.sy || (pin.angle !== undefined && Math.abs(pin.angle) > 1e-9))
}

function preview(): void {
  const doc = store.doc
  const p = store.state.puppet
  if (!doc || !p) return
  const def = moved(p) ? puppetDeformed(p) : null
  if (!def) {
    doc.display.setFilter(null, null)
  } else {
    const { width, height } = doc.snapshot
    const field = meshField(def.mesh, def, width, height, PREVIEW_NODES)
    doc.display.setFilter(p.layerId, { kind: 'field', radius: 1, field, canvas: { w: width, h: height } })
  }
  viewport.invalidate()
}

export function beginPuppetWarp(): void {
  const doc = store.doc
  if (!doc) return
  if (doc.selection) {
    notify('refusal', 'Puppet Warp works on whole layers; deselect first.')
    return
  }
  const layer = guardLayer(doc, {
    group: 'use Puppet Warp',
    hidden: 'use Puppet Warp',
    text: 'using Puppet Warp',
    mask: 'Puppet Warp on layer masks is not supported yet.',
    locks: { verb: 'use Puppet Warp', refuse: ['pixels'] },
  })
  if (!layer) return
  const { width, height, revision } = doc.snapshot
  store.set({ puppet: { layerId: layer.id, revision, cover: null, pins: [], selected: null, settings: { ...PUPPET_DEFAULTS }, showMesh: true }, menu: null })
  viewport.invalidate()
  let level = 0
  while (level < 4 && Math.max(width, height) / 2 ** level > COVER_MAX) level++
  void guarded(async () => {
    const { rect, rgba } = await doc.readLayerLevel(layer.id, level)
    const cover: Coverage = { data: rgba, w: rect.w, h: rect.h, scale: width / Math.max(1, rect.w) }
    const waiting = (p: PuppetSession | null): p is PuppetSession => !!p && !p.cover && p.layerId === layer.id && p.revision === revision
    store.set((s) => patchDocUi(s, doc.id, (ui) => (waiting(ui.puppet) ? { puppet: { ...ui.puppet, cover } } : {})))
    const p = store.state.puppet
    if (store.state.activeDoc === doc.id && p?.cover === cover && !puppetMesh(p)) notify('refusal', 'Could not use Puppet Warp because the layer is empty.')
    viewport.invalidate()
  })
}

export function setPuppetSettings(patch: Partial<PuppetSettings>): void {
  const p = store.state.puppet
  if (!p) return
  store.set({ puppet: { ...p, settings: { ...p.settings, ...patch } } })
  preview()
}

export function setPuppetShowMesh(showMesh: boolean): void {
  const p = store.state.puppet
  if (!p) return
  store.set({ puppet: { ...p, showMesh } })
  viewport.invalidate()
}

export function addPuppetPin(x: number, y: number): void {
  const p = store.state.puppet
  if (!p) return
  const def = puppetDeformed(p)
  const rest = def && mapOnMesh(def.mesh.tris, def.x, def.y, def.mesh.vx, def.mesh.vy, x, y)
  if (!rest) return
  store.set({ puppet: { ...p, pins: [...p.pins, { sx: rest[0], sy: rest[1], x, y }], selected: p.pins.length } })
  viewport.invalidate()
}

export function selectPuppetPin(index: number | null): void {
  const p = store.state.puppet
  if (!p) return
  store.set({ puppet: { ...p, selected: index } })
  viewport.invalidate()
}

export function movePuppetPin(index: number, x: number, y: number): void {
  const p = store.state.puppet
  if (!p || !p.pins[index]) return
  const pins = p.pins.map((pin, i): Pin => (i === index ? { ...pin, x, y } : pin))
  store.set({ puppet: { ...p, pins, selected: index } })
  preview()
}

export function setPuppetPinAngle(index: number, angle: number | null): void {
  const p = store.state.puppet
  const pin = p?.pins[index]
  if (!p || !pin) return
  const { angle: _old, ...rest } = pin
  const next: Pin = angle === null ? rest : { ...rest, angle }
  store.set({ puppet: { ...p, pins: p.pins.map((q, i) => (i === index ? next : q)), selected: index } })
  preview()
}

export function removePuppetPin(index: number): void {
  const p = store.state.puppet
  if (!p) return
  store.set({ puppet: { ...p, pins: p.pins.filter((_, i) => i !== index), selected: null } })
  preview()
}

export function removeAllPuppetPins(): void {
  const p = store.state.puppet
  if (!p) return
  store.set({ puppet: { ...p, pins: [], selected: null } })
  preview()
}

export function commitPuppetWarp(): void {
  const doc = store.doc
  const p = store.state.puppet
  if (!doc || !p) return
  store.set({ puppet: null })
  const clear = () => {
    doc.display.setFilter(null, null)
    viewport.invalidate()
  }
  const def = moved(p) ? puppetDeformed(p) : null
  if (!def) return clear()
  const { width, height } = doc.snapshot
  const nodes = Math.min(COMMIT_MAX_NODES, Math.ceil(Math.max(width, height) / COMMIT_CELL) + 1)
  const field = meshField(def.mesh, def, width, height, nodes)
  const bin = new Uint8Array(field.d.buffer.slice(0))
  void guarded(() =>
    doc.commit('Puppet Warp', [op('filter.liquify', p.layerId, { gw: field.gw, gh: field.gh, binary_index: 0 })], { bin, onApply: clear }),
  ).finally(clear)
}

export function cancelPuppetWarp(): void {
  const doc = store.doc
  store.set({ puppet: null })
  doc?.display.setFilter(null, null)
  viewport.invalidate()
}
