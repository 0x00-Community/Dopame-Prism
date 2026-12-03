import assert from 'node:assert/strict'
import { afterEach, describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { setSmartFilter } from '../layers/smartFilters.ts'
import { editSmartFilter, finishWorkerFilters, smartFilterLabel } from './filters.ts'

const OLD_UI = { dialog: 'filterGallery', slots: ['charcoal', {}, true, [37, 116, 255], [], 0] }

function smartDoc(filters: ReadonlyArray<{ args: Record<string, unknown>; enabled: boolean }>, commits: Array<{ label: string; ops: readonly EditOp[] }>): DocumentSession {
  const layer = { id: 'L1', name: 'Layer', kind: 'smart', visible: true, smart: { filters } }
  return {
    id: 'd',
    layers: [layer],
    activeLayer: layer,
    activeLayerId: 'L1',
    maskTarget: false,
    dropPreview: async () => {},
    commit: async (label: string, ops: readonly EditOp[]) => void commits.push({ label, ops }),
  } as unknown as DocumentSession
}

describe('editing a Filter Gallery smart filter', () => {
  const { docs, activeDoc, dialog, filterEdit, lastFilter, status } = store.state
  afterEach(() => store.set({ docs, activeDoc, dialog, filterEdit, lastFilter, status }))

  test('replaces the filters of its stack in place and keeps the later filters and their state', async () => {
    const commits: Array<{ label: string; ops: readonly EditOp[] }> = []
    const blur = { kind: 'gaussian_blur', radius: 2 }
    const later = { kind: 'add_noise', amount: 0.1, distribution: 'uniform', monochromatic: false, seed: 1 }
    const doc = smartDoc(
      [
        { args: blur, enabled: true },
        { args: { kind: 'charcoal', thickness: 5, detail: 2, balance: 70, ui: OLD_UI }, enabled: true },
        { args: { kind: 'texturizer', scaling: 150, relief: 30, texture: 2, ui: OLD_UI }, enabled: true },
        { args: later, enabled: false },
      ],
      commits,
    )
    store.set({ docs: [doc] as AppState['docs'], activeDoc: 'd', dialog: 'filterGallery', filterEdit: { layerId: 'L1', index: 1, label: 'Charcoal' } })
    await finishWorkerFilters([
      { kind: 'charcoal', radius: 1, art: { thickness: 5, detail: 4, balance: 40 } },
      { kind: 'texturizer', radius: 1, art: { scaling: 150, relief: 20, texture: 2 } },
      { kind: 'underpainting', radius: 1, art: { brush_size: 20, texture_coverage: 30, relief: 10 } },
    ])
    assert.equal(store.state.filterEdit, null)
    assert.equal(commits.length, 1)
    assert.equal(commits[0]!.label, 'Edit Charcoal')
    const ops = commits[0]!.ops.map((o) => [o.op, o.args] as const)
    const ui = (commits[0]!.ops[3]!.args as { ui: { dialog: string } }).ui
    assert.equal(ui.dialog, 'filterGallery')
    assert.deepEqual(ops, [
      ['layer.smart.filter.delete', { index: 3 }],
      ['layer.smart.filter.delete', { index: 2 }],
      ['layer.smart.filter.delete', { index: 1 }],
      ['filter.apply', { kind: 'charcoal', thickness: 5, detail: 4, balance: 40, foreground: [0, 0, 0], background: [255, 255, 255], ui }],
      ['filter.apply', { kind: 'texturizer', scaling: 150, relief: 20, texture: 2, ui }],
      ['filter.apply', { kind: 'underpainting', brush_size: 20, texture_coverage: 30, relief: 10, ui }],
      ['filter.apply', later],
      ['layer.smart.filter.set', { index: 4, enabled: false }],
    ])
  })
})

describe('a Photoshop smart filter the editor keeps without applying', () => {
  const { docs, activeDoc, dialog, filterEdit, status, notice } = store.state
  afterEach(() => store.set({ docs, activeDoc, dialog, filterEdit, status, notice }))
  const kept = { kind: 'psd_kept', name: 'Liquify...', class: 'LqFy', enabled: false, descriptor: '00' }

  test('is labelled by its Photoshop name and our filters by their own label', () => {
    assert.equal(smartFilterLabel(kept), 'Liquify')
    assert.equal(smartFilterLabel({ kind: 'psd_kept' }), 'Photoshop Filter')
    assert.equal(smartFilterLabel({ kind: 'gaussian_blur', radius: 2 }), 'Gaussian Blur')
  })

  test('refuses to be edited or enabled and commits nothing', () => {
    const commits: Array<{ label: string; ops: readonly EditOp[] }> = []
    store.set({ docs: [smartDoc([{ args: kept, enabled: false }], commits)] as AppState['docs'], activeDoc: 'd', dialog: null, filterEdit: null })
    editSmartFilter('L1', 0)
    assert.equal(store.state.dialog, null)
    assert.match(store.state.notice?.text ?? '', /^Liquify is a Photoshop smart filter/)
    setSmartFilter('L1', 0, true)
    assert.match(store.state.notice?.text ?? '', /stays off/)
    setSmartFilter('L1', 0, false)
    assert.deepEqual(commits.map((c) => c.label), ['Disable Smart Filter'])
  })
})
