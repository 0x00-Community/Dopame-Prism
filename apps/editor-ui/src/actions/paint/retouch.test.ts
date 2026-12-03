import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { contentAwareMove, patchSelection } from './retouch.ts'

function fakeDoc(): { session: DocumentSession; commits: { label: string; ops: EditOp[] }[] } {
  const commits: { label: string; ops: EditOp[] }[] = []
  const layer = { id: 'L1', name: 'Layer 1', kind: 'pixel', visible: true, parent_id: null }
  const session = {
    id: 'retouch-doc',
    selection: { x: 10, y: 10, w: 20, h: 20 },
    activeLayer: layer,
    activeLayerId: 'L1',
    layers: [layer],
    channelTarget: null,
    maskTarget: false,
    quickMask: null,
    commit: async (label: string, ops: EditOp[]) => {
      commits.push({ label, ops })
    },
  } as unknown as DocumentSession
  return { session, commits }
}

const settle = () => new Promise((resolve) => setTimeout(resolve, 0))

function shape(ops: EditOp[]): unknown[] {
  return ops.map(({ op, args }) => {
    const { seed, ...rest } = args as { seed?: number }
    return { op, ...rest, ...(seed === undefined ? {} : { seeded: typeof seed === 'number' }) }
  })
}

describe('Patch and Content-Aware Move', () => {
  test('a content-aware patch sends its structure and color in one op', async () => {
    const doc = fakeDoc()
    store.set((s) => ({ docs: [doc.session] as AppState['docs'], activeDoc: doc.session.id, patch: { ...s.patch, kind: 'content_aware', structure: 6, color: 3 } }))
    patchSelection(40, -5)
    await settle()
    assert.deepEqual(shape(doc.commits[0]!.ops), [{ op: 'patch.apply', dx: 40, dy: -5, mode: 'content_aware', structure: 6, color: 3, seeded: true }])
    store.set((s) => ({ patch: { ...s.patch, kind: 'normal' }, docs: [], activeDoc: null, status: '' }))
  })

  test('a move blends the object at the drop point, then fills the hole it left', async () => {
    const doc = fakeDoc()
    store.set({ docs: [doc.session] as AppState['docs'], activeDoc: doc.session.id, caMove: { mode: 'move', structure: 5, color: 7 } })
    contentAwareMove(30, 4)
    await settle()
    assert.deepEqual(shape(doc.commits[0]!.ops), [
      { op: 'selection.translate', dx: 30, dy: 4 },
      { op: 'patch.apply', dx: -30, dy: -4, mode: 'content_aware', structure: 5, color: 7, seeded: true },
      { op: 'selection.translate', dx: -30, dy: -4 },
      { op: 'fill.content_aware', seeded: true },
      { op: 'selection.translate', dx: 30, dy: 4 },
    ])
    store.set({ caMove: { mode: 'extend', structure: 4, color: 0 } })
    contentAwareMove(30, 4)
    await settle()
    assert.deepEqual(shape(doc.commits[1]!.ops).map((o) => (o as { op: string }).op), ['selection.translate', 'patch.apply'])
    store.set({ caMove: { mode: 'move', structure: 4, color: 0 }, docs: [], activeDoc: null, status: '' })
  })
})
