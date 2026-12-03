import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { commitLayerValue, previewLayerValue } from '../layers/layers.ts'
import { commitMaskProperties, previewMaskProperties } from '../layers/masks.ts'
import { carryDocState, docState } from './docState.ts'

function fakeDoc(id: string): { session: DocumentSession; commits: string[] } {
  const commits: string[] = []
  const layers = [{ id: 'L1', name: 'Layer 1', kind: 'raster', visible: true, parent_id: null, opacity: 1, fill: 1, mask: {} }]
  const session = {
    id,
    layers,
    activeLayer: layers[0],
    activeLayerId: 'L1',
    commit: async (label: string, ops: EditOp[], options: { amend?: boolean } = {}) => {
      commits.push(`${label}:${ops[0]?.op}:${options.amend ? 'amend' : 'new'}`)
    },
  } as unknown as DocumentSession
  return { session, commits }
}

const settle = () => new Promise((resolve) => setTimeout(resolve, 0))

describe('state attached to a document session', () => {
  test('each session gets its own state, created once', () => {
    const a = fakeDoc('a').session
    const b = fakeDoc('b').session
    let made = 0
    const state = docState(() => ({ n: made++ }))
    state(a).n += 10
    assert.equal(state(a).n, 10)
    assert.equal(state(b).n, 1)
    assert.equal(made, 2)
  })

  test('a replacement session after a worker restart keeps the state', () => {
    const old = fakeDoc('old').session
    const next = fakeDoc('next').session
    const state = docState(() => ({ chain: 'idle' }))
    state(old).chain = 'busy'
    carryDocState(old, next)
    assert.equal(state(next).chain, 'busy')
    assert.equal(state(next), state(old))
  })

  test('slider previews amend their own history step per document', async () => {
    const a = fakeDoc('a')
    const b = fakeDoc('b')
    store.set({ docs: [a.session, b.session] as AppState['docs'], activeDoc: 'a' })
    previewLayerValue('L1', 'opacity', 0.5)
    previewLayerValue('L1', 'opacity', 0.4)
    commitLayerValue('L1', 'opacity', 0.3)
    previewMaskProperties('L1', { density: 0.5 })
    previewMaskProperties('L1', { density: 0.4 })
    commitMaskProperties('L1', { density: 0.3 })
    store.set({ activeDoc: 'b' })
    previewLayerValue('L1', 'fill', 0.5)
    commitLayerValue('L1', 'fill', 0.2)
    await settle()
    assert.deepEqual(a.commits, [
      'Layer Opacity:layer.opacity.set:new',
      'Layer Opacity:layer.opacity.set:amend',
      'Layer Opacity:layer.opacity.set:amend',
      'Mask Properties:mask.properties:new',
      'Mask Properties:mask.properties:amend',
      'Mask Properties:mask.properties:amend',
    ])
    assert.deepEqual(b.commits, ['Fill Opacity:layer.fill.set:new', 'Fill Opacity:layer.fill.set:amend'])
    store.set({ docs: [], activeDoc: null })
  })
})
