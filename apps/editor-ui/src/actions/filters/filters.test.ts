import assert from 'node:assert/strict'
import { afterEach, describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { setSmartFilter } from '../layers/smartFilters.ts'
import { editSmartFilter, finishWorkerFilters, previewWorkerFilter, previewWorkerFilters, smartFilterLabel } from './filters.ts'

const OLD_UI = { dialog: 'filterGallery', slots: ['charcoal', {}, true, [37, 116, 255], [], 0] }

type Commit = { label: string; ops: readonly EditOp[]; preview?: boolean }

function smartDoc(filters: ReadonlyArray<{ args: Record<string, unknown>; enabled: boolean }>, commits: Commit[], revision = 7): DocumentSession {
  const layer = { id: 'L1', name: 'Layer', kind: 'smart', visible: true, smart: { filters } }
  return {
    id: 'd',
    snapshot: { revision, width: 64, height: 64, nodes: [layer] },
    layers: [layer],
    activeLayer: layer,
    activeLayerId: 'L1',
    maskTarget: false,
    dropPreview: async () => {},
    commit: async (label: string, ops: readonly EditOp[]) => void commits.push({ label, ops }),
    commitPreview: async (label: string, ops: readonly EditOp[]) => void commits.push({ label, ops, preview: true }),
  } as unknown as DocumentSession
}

describe('editing a Filter Gallery smart filter', () => {
  const { docs, activeDoc, dialog, filterEdit, lastFilter, status } = store.state
  afterEach(() => store.set({ docs, activeDoc, dialog, filterEdit, lastFilter, status }))

  test('replaces the filters of its stack in place and keeps the later filters and their state', async () => {
    const commits: Commit[] = []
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

describe('two applications of the same Filter Gallery set', () => {
  const { docs, activeDoc, dialog, filterEdit, lastFilter, status } = store.state
  afterEach(() => store.set({ docs, activeDoc, dialog, filterEdit, lastFilter, status }))
  const charcoal = { kind: 'charcoal', radius: 1, art: { thickness: 5, detail: 2, balance: 70 } } as const
  const texturizer = { kind: 'texturizer', radius: 1, art: { scaling: 150, relief: 30, texture: 2 } } as const
  const stored = (group: number) => [
    { args: { kind: 'charcoal', thickness: 5, detail: 2, balance: 70, ui: { ...OLD_UI, group } }, enabled: true },
    { args: { kind: 'texturizer', scaling: 150, relief: 30, texture: 2, ui: { ...OLD_UI, group } }, enabled: true },
  ]

  test('stamp each application with the revision it was applied at', async () => {
    const commits: Commit[] = []
    store.set({ docs: [smartDoc([], commits, 3)] as AppState['docs'], activeDoc: 'd', dialog: 'filterGallery', filterEdit: null })
    await finishWorkerFilters([charcoal, texturizer])
    store.set({ docs: [smartDoc([], commits, 4)] as AppState['docs'] })
    await finishWorkerFilters([charcoal, texturizer])
    const groups = commits.map((c) => c.ops.map((o) => (o.args as { ui?: { group?: number } }).ui?.group))
    assert.deepEqual(groups, [
      [3, 3],
      [4, 4],
    ])
  })

  test('are edited one set at a time', async () => {
    const commits: Commit[] = []
    store.set({ docs: [smartDoc([...stored(3), ...stored(4)], commits, 9)] as AppState['docs'], activeDoc: 'd', dialog: 'filterGallery', filterEdit: { layerId: 'L1', index: 2, label: 'Charcoal' } })
    await finishWorkerFilters([{ ...charcoal, art: { thickness: 2, detail: 1, balance: 10 } }])
    const ops = commits[0]!.ops.map((o) => [o.op, o.args] as const)
    assert.deepEqual(ops, [
      ['layer.smart.filter.delete', { index: 3 }],
      ['layer.smart.filter.delete', { index: 2 }],
      ['filter.apply', { kind: 'charcoal', thickness: 2, detail: 1, balance: 10, foreground: [0, 0, 0], background: [255, 255, 255], ui: { ...(ops[2]![1] as { ui: typeof OLD_UI }).ui, group: 9 } }],
    ])
  })

  test('sets applied before the stamp still edit as one run of equal settings', async () => {
    const commits: Commit[] = []
    const legacy = stored(0).map((f) => ({ ...f, args: { ...f.args, ui: OLD_UI } }))
    store.set({ docs: [smartDoc([...legacy, ...stored(4)], commits)] as AppState['docs'], activeDoc: 'd', dialog: 'filterGallery', filterEdit: { layerId: 'L1', index: 0, label: 'Charcoal' } })
    await finishWorkerFilters([charcoal])
    assert.deepEqual(
      commits[0]!.ops.map((o) => o.op),
      ['layer.smart.filter.delete', 'layer.smart.filter.delete', 'layer.smart.filter.delete', 'layer.smart.filter.delete', 'filter.apply', 'filter.apply', 'filter.apply'],
    )
  })
})

describe('previewing an edited Filter Gallery smart filter', () => {
  const { docs, activeDoc, dialog, filterEdit, lastFilter, status } = store.state
  afterEach(() => store.set({ docs, activeDoc, dialog, filterEdit, lastFilter, status }))
  const later = { kind: 'gaussian_blur', radius: 2 }
  const list = [
    { args: { kind: 'charcoal', thickness: 5, detail: 2, balance: 70, ui: { ...OLD_UI, group: 2 } }, enabled: true },
    { args: { kind: 'texturizer', scaling: 150, relief: 30, texture: 2, ui: { ...OLD_UI, group: 2 } }, enabled: true },
    { args: later, enabled: false },
  ]

  test('shows the new settings in place of the edited set, without a group stamp', async () => {
    const commits: Commit[] = []
    store.set({ docs: [smartDoc(list, commits)] as AppState['docs'], activeDoc: 'd', dialog: 'filterGallery', filterEdit: { layerId: 'L1', index: 1, label: 'Texturizer' } })
    await previewWorkerFilters([{ kind: 'charcoal', radius: 1, art: { thickness: 1, detail: 1, balance: 1 } }])
    assert.equal(commits.length, 1)
    assert.equal(commits[0]!.preview, true)
    assert.deepEqual(
      commits[0]!.ops.map((o) => [o.op, o.args] as const),
      [
        ['layer.smart.filter.delete', { index: 2 }],
        ['layer.smart.filter.delete', { index: 1 }],
        ['layer.smart.filter.delete', { index: 0 }],
        ['filter.apply', { kind: 'charcoal', thickness: 1, detail: 1, balance: 1, foreground: [0, 0, 0], background: [255, 255, 255] }],
        ['filter.apply', later],
        ['layer.smart.filter.set', { index: 1, enabled: false }],
      ],
    )
    assert.notEqual(store.state.filterEdit, null)
  })

  test('with Preview off shows the layer without the edited set', async () => {
    const commits: Commit[] = []
    store.set({ docs: [smartDoc(list, commits)] as AppState['docs'], activeDoc: 'd', dialog: 'filterGallery', filterEdit: { layerId: 'L1', index: 0, label: 'Charcoal' } })
    await previewWorkerFilters(null)
    assert.deepEqual(
      commits[0]!.ops.map((o) => o.op),
      ['layer.smart.filter.delete', 'layer.smart.filter.delete', 'layer.smart.filter.delete', 'filter.apply', 'layer.smart.filter.set'],
    )
  })

  test('of a single filter replaces its settings in place, and Preview off turns it off', async () => {
    const commits: Commit[] = []
    store.set({ docs: [smartDoc([{ args: { kind: 'oil_paint', stylization: 1 }, enabled: true }], commits)] as AppState['docs'], activeDoc: 'd', dialog: 'oilPaint', filterEdit: { layerId: 'L1', index: 0, label: 'Oil Paint' } })
    await previewWorkerFilter({ kind: 'gaussian_blur', radius: 4 })
    await previewWorkerFilter(null)
    assert.deepEqual(
      commits.map((c) => [c.preview, c.ops.map((o) => [o.op, o.args])]),
      [
        [true, [['layer.smart.filter.set', { index: 0, enabled: true, args: { kind: 'gaussian_blur', radius: 4 } }]]],
        [true, [['layer.smart.filter.set', { index: 0, enabled: false }]]],
      ],
    )
  })

  test('is skipped once the edit has ended', async () => {
    const commits: Commit[] = []
    store.set({ docs: [smartDoc(list, commits)] as AppState['docs'], activeDoc: 'd', dialog: 'filterGallery', filterEdit: { layerId: 'L1', index: 0, label: 'Charcoal' } })
    const pending = previewWorkerFilters([])
    store.set({ filterEdit: null })
    await pending
    assert.equal(commits.length, 0)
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
    const commits: Commit[] = []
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
