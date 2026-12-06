import assert from 'node:assert/strict'
import { createHash } from 'node:crypto'
import { describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import { PUPPET_DEFAULTS } from '../../model/geometry/puppet.ts'
import { buildPuppetMesh } from '../../model/geometry/puppetMesh.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { switchDocument } from '../core/modal.ts'
import { addPuppetPin, beginPuppetWarp, commitPuppetWarp, movePuppetPin, puppetMesh } from './puppet.ts'

const SIZE = 64

interface Commit {
  readonly label: string
  readonly ops: EditOp[]
  readonly bin: Uint8Array | undefined
}

interface Fake {
  readonly session: DocumentSession
  readonly commits: Commit[]
  readonly rgba: Uint8Array
}

function square(x0: number, y0: number, side: number): Uint8Array {
  const rgba = new Uint8Array(SIZE * SIZE * 4)
  for (let y = y0; y < y0 + side; y++) for (let x = x0; x < x0 + side; x++) rgba.fill(255, (y * SIZE + x) * 4, (y * SIZE + x) * 4 + 4)
  return rgba
}

function fake(id: string, layerId: string, rgba: Uint8Array): Fake {
  const commits: Commit[] = []
  const layer = { id: layerId, name: 'Layer 1', kind: 'pixel', visible: true, parent_id: null, bounds: { x: 0, y: 0, w: SIZE, h: SIZE } }
  const session = {
    id,
    snapshot: { width: SIZE, height: SIZE, name: id },
    selection: null,
    activeLayer: layer,
    activeLayerId: layerId,
    layers: [layer],
    channelTarget: null,
    maskTarget: false,
    quickMask: null,
    display: { setFilter: () => undefined, setTransform: () => undefined, setFloat: () => undefined, setHidden: () => undefined },
    readLayerLevel: async () => ({ rect: { x: 0, y: 0, w: SIZE, h: SIZE }, rgba }),
    commit: async (label: string, ops: EditOp[], opts?: { bin?: Uint8Array }) => {
      commits.push({ label, ops, bin: opts?.bin })
    },
  } as unknown as DocumentSession
  return { session, commits, rgba }
}

function open(...docs: Fake[]): void {
  store.set({ docs: docs.map((d) => d.session) as AppState['docs'], activeDoc: docs[0]!.session.id, docUi: {}, puppet: null, menu: null, dialog: null, notice: null, status: '' })
}

const settle = () => new Promise((resolve) => setTimeout(resolve, 0))

async function warp(doc: Fake): Promise<void> {
  addPuppetPin(16, 16)
  movePuppetPin(0, 20, 18)
  commitPuppetWarp()
  await settle()
  assert.equal(doc.commits.length, 1)
}

function digest(c: Commit | undefined): string {
  return createHash('sha256').update(c?.bin ?? new Uint8Array(0)).digest('hex')
}

function meshOf(rgba: Uint8Array) {
  return buildPuppetMesh({ data: rgba, w: SIZE, h: SIZE, scale: 1 }, PUPPET_DEFAULTS)
}

describe('Puppet Warp draft per document', () => {
  test('a draft parked in one document keeps its mesh while another document opens Puppet Warp', async () => {
    const a = fake('puppet-a', 'LA', square(8, 8, 24))
    const b = fake('puppet-b', 'LB', square(36, 36, 20))
    open(a, b)
    beginPuppetWarp()
    await settle()
    assert.deepEqual(puppetMesh(store.state.puppet!)?.vx, meshOf(a.rgba)?.vx)
    assert.equal(switchDocument(b.session.id), true)
    beginPuppetWarp()
    await settle()
    assert.equal(switchDocument(a.session.id), true)
    assert.equal(store.state.puppet?.layerId, 'LA')
    assert.deepEqual(puppetMesh(store.state.puppet!)?.vx, meshOf(a.rgba)?.vx)
    await warp(a)
    assert.equal(a.commits[0]!.label, 'Puppet Warp')
    assert.equal(a.commits[0]!.ops[0]!.op, 'filter.liquify')
    assert.equal(b.commits.length, 0)
  })

  test('a duplicate with the same layer id never lends its pixels to the original', async () => {
    const solo = fake('puppet-solo', 'L1', square(8, 8, 24))
    open(solo)
    beginPuppetWarp()
    await settle()
    await warp(solo)
    const a = fake('puppet-orig', 'L1', square(8, 8, 24))
    const b = fake('puppet-dup', 'L1', square(30, 30, 30))
    open(a, b)
    beginPuppetWarp()
    await settle()
    assert.equal(switchDocument(b.session.id), true)
    beginPuppetWarp()
    await settle()
    assert.equal(switchDocument(a.session.id), true)
    assert.deepEqual(puppetMesh(store.state.puppet!)?.vx, meshOf(a.rgba)?.vx)
    await warp(a)
    assert.equal(digest(a.commits[0]), digest(solo.commits[0]))
  })

  test('a coverage read that lands after the user switched away goes to the draft that asked for it', async () => {
    const a = fake('puppet-late-a', 'LA', square(8, 8, 24))
    const b = fake('puppet-late-b', 'LB', square(36, 36, 20))
    open(a, b)
    beginPuppetWarp()
    assert.equal(switchDocument(b.session.id), true)
    await settle()
    assert.equal(store.state.puppet, null)
    assert.equal(switchDocument(a.session.id), true)
    assert.deepEqual(puppetMesh(store.state.puppet!)?.vx, meshOf(a.rgba)?.vx)
    store.set({ puppet: null, docs: [], activeDoc: null, docUi: {} })
  })
})
