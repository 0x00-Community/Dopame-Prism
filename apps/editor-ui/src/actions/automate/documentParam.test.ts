import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { autoAdjust } from '../image/adjust.ts'
import { duplicateLayer, flattenImage, mergeVisible, newLayer, stampVisible } from '../layers/layers.ts'
import { deselect, featherSelection, invertSelection, selectAll } from '../select/selection.ts'

interface FakeDoc {
  readonly session: DocumentSession
  readonly commits: string[]
}

function fakeDoc(id: string): FakeDoc {
  const commits: string[] = []
  const layers = [
    { id: `${id}-bg`, name: 'Background', kind: 'pixel', visible: true, parent_id: null },
    { id: `${id}-1`, name: 'Layer 1', kind: 'pixel', visible: true, parent_id: null },
  ]
  const session = {
    id,
    layers,
    activeLayer: layers[1],
    activeLayerId: layers[1]!.id,
    selection: { x: 0, y: 0, w: 4, h: 4 },
    channelTarget: null,
    maskTarget: false,
    quickMask: null,
    commit: async (label: string, ops: EditOp[]) => {
      commits.push(`${label}:${ops[0]?.op}`)
    },
  } as unknown as DocumentSession
  return { session, commits }
}

const settle = () => new Promise((resolve) => setTimeout(resolve, 0))

describe('commands with a document parameter', () => {
  test('act on the given document, not on the foreground one', async () => {
    const front = fakeDoc('front')
    const back = fakeDoc('back')
    store.set({ docs: [front.session, back.session] as AppState['docs'], activeDoc: 'front', macroRecording: null })
    newLayer(back.session)
    duplicateLayer(back.session)
    mergeVisible(back.session)
    stampVisible(back.session)
    flattenImage(back.session)
    autoAdjust('tone', back.session)
    selectAll(back.session)
    featherSelection(2, back.session)
    invertSelection(back.session)
    deselect(back.session)
    await settle()
    assert.deepEqual(front.commits, [])
    assert.deepEqual(back.commits, [
      'New Layer:layer.create',
      'Duplicate Layer:layer.duplicate',
      'Merge Visible:layer.merge',
      'Stamp Visible:layer.stamp',
      'Flatten Image:layer.merge',
      'Auto Tone:adjust.auto',
      'Select All:selection.set',
      'Feather:selection.feather',
      'Select Inverse:selection.invert',
      'Deselect:selection.clear',
    ])
  })

  test('default to the foreground document when called without one', async () => {
    const front = fakeDoc('front')
    store.set({ docs: [front.session] as AppState['docs'], activeDoc: 'front' })
    newLayer()
    selectAll()
    await settle()
    assert.deepEqual(front.commits, ['New Layer:layer.create', 'Select All:selection.set'])
    store.set({ docs: [], activeDoc: null })
  })
})
