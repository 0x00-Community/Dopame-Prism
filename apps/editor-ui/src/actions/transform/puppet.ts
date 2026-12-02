import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import { puppetField, sourcePoint, type Pin } from '../../model/geometry/puppet.ts'
import { guardLayer } from '../core/guard.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { notify } from '../../state/notify.ts'

function preview(): void {
  const doc = store.doc
  const p = store.state.puppet
  if (!doc || !p) return
  const moved = p.pins.some((pin) => pin.x !== pin.sx || pin.y !== pin.sy)
  if (!moved) {
    doc.display.setFilter(null, null)
  } else {
    const { width, height } = doc.snapshot
    const field = puppetField(p.pins, width, height, 129)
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
  store.set({ puppet: { layerId: layer.id, pins: [], selected: null }, menu: null })
  viewport.invalidate()
}

export function addPuppetPin(x: number, y: number): void {
  const p = store.state.puppet
  if (!p) return
  const [sx, sy] = sourcePoint(p.pins, x, y)
  store.set({ puppet: { ...p, pins: [...p.pins, { sx, sy, x, y }], selected: p.pins.length } })
  viewport.invalidate()
}

export function movePuppetPin(index: number, x: number, y: number): void {
  const p = store.state.puppet
  if (!p || !p.pins[index]) return
  const pins = p.pins.map((pin, i): Pin => (i === index ? { ...pin, x, y } : pin))
  store.set({ puppet: { ...p, pins, selected: index } })
  preview()
}

export function removePuppetPin(index: number): void {
  const p = store.state.puppet
  if (!p) return
  store.set({ puppet: { ...p, pins: p.pins.filter((_, i) => i !== index), selected: null } })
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
  if (!p.pins.some((pin) => pin.x !== pin.sx || pin.y !== pin.sy)) return clear()
  const { width, height } = doc.snapshot
  const field = puppetField(p.pins, width, height, 513)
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
