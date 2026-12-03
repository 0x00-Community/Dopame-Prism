import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { setViewport, viewportPort } from '../../platform/viewport.ts'
import { activeModal } from '../core/modal.ts'
import { caFillEdit } from './contentAwareFill.ts'

interface FakeDoc {
  readonly session: DocumentSession
  readonly calls: string[]
  readonly args: Record<string, unknown>[]
}

const SEL = { x: 40, y: 40, w: 20, h: 20 }

function fakeDoc(selection: typeof SEL | null): FakeDoc {
  const calls: string[] = []
  const args: Record<string, unknown>[] = []
  const layer = { id: 'L1', name: 'Layer 1', kind: 'pixel', visible: true, parent_id: null }
  const inside = (x: number, y: number) => !!selection && x >= selection.x && x < selection.x + selection.w && y >= selection.y && y < selection.y + selection.h
  const session = {
    id: 'ca-doc',
    snapshot: { width: 200, height: 100 },
    selection,
    selected: inside,
    activeLayer: layer,
    activeLayerId: 'L1',
    layers: [layer],
    channelTarget: null,
    maskTarget: false,
    quickMask: null,
    dropPreview: async () => {
      calls.push('drop')
    },
    commitPreview: async (label: string, edits: readonly { args: Record<string, unknown> }[]) => {
      calls.push(`preview ${label}`)
      args.push(edits[0]!.args)
    },
  } as unknown as DocumentSession
  return { session, calls, args }
}

function open(doc: FakeDoc): void {
  store.set({ docs: [doc.session] as AppState['docs'], activeDoc: doc.session.id, caFill: null, status: '', notice: null })
}

const draft = () => store.state.caFill

const count = (mask: Uint8Array) => mask.reduce((n, v) => n + (v ? 1 : 0), 0)

describe('Content-Aware Fill as a modal edit', () => {
  test('refuses without a selection and opens a draft with one', () => {
    open(fakeDoc(null))
    caFillEdit.begin()
    assert.equal(draft(), null)
    assert.equal(store.state.status, 'Content-Aware Fill needs a selection around what to replace.')
    const saved = viewportPort()
    let redraws = 0
    setViewport({ width: 10, height: 10, dpr: 1, invalidate: () => redraws++ })
    open(fakeDoc(SEL))
    caFillEdit.begin()
    assert.equal(draft()?.sampling, 'auto')
    assert.equal(redraws, 1)
    assert.equal(caFillEdit.active(store.state), true)
    assert.equal(activeModal(), caFillEdit)
    caFillEdit.cancel()
    assert.equal(redraws, 2)
    assert.equal(draft(), null)
    setViewport(saved)
  })

  test('the automatic sampling area is the padded box around the selection minus the hole', () => {
    const doc = fakeDoc(SEL)
    open(doc)
    caFillEdit.begin()
    const mask = caFillEdit.sampleMask(doc.session, draft()!)
    assert.equal(count(mask), (40 + 20 + 64) * 100 - SEL.w * SEL.h)
    caFillEdit.update({ sampling: 'rectangular' })
    const rect = caFillEdit.sampleMask(doc.session, draft()!)
    assert.equal(count(rect), (20 + 2 * 16) ** 2 - SEL.w * SEL.h)
    caFillEdit.cancel()
  })

  test('painting keeps a custom mask on the edit and reports only the strokes after the first', () => {
    const doc = fakeDoc(SEL)
    open(doc)
    caFillEdit.begin()
    caFillEdit.paintSample(5, 5, false)
    assert.equal(draft()?.sampling, 'custom')
    assert.equal(caFillEdit.takeSampleDirty(), null)
    caFillEdit.paintSample(100, 50, false)
    assert.deepEqual(caFillEdit.takeSampleDirty(), { x: 80, y: 30, w: 41, h: 41 })
    assert.equal(caFillEdit.takeSampleDirty(), null)
    const custom = caFillEdit.sampleMask(doc.session, draft()!)
    assert.equal(caFillEdit.sampleMask(doc.session, draft()!), custom)
    assert.equal(custom[50 * 200 + 100], 0)
    assert.equal(custom[50 * 200 + 50], 0)
    assert.equal(custom[90 * 200 + 10], 255)
    caFillEdit.cancel()
  })

  test('cancel drops the worker preview only after a preview was shown', async () => {
    const doc = fakeDoc(SEL)
    open(doc)
    caFillEdit.begin()
    caFillEdit.cancel()
    await new Promise((resolve) => setTimeout(resolve, 0))
    assert.deepEqual(doc.calls, [])
    caFillEdit.begin()
    caFillEdit.preview()
    caFillEdit.cancel()
    await new Promise((resolve) => setTimeout(resolve, 20))
    assert.deepEqual(doc.calls, ['preview Content-Aware Fill', 'drop'])
    store.set({ docs: [], activeDoc: null, status: '', notice: null })
  })
  test('fill settings reach the op, refresh a shown preview and carry over to the next fill', async () => {
    const doc = fakeDoc(SEL)
    open(doc)
    caFillEdit.begin()
    caFillEdit.update({ rotation: 'full' })
    await new Promise((resolve) => setTimeout(resolve, 0))
    assert.deepEqual(doc.calls, [])
    caFillEdit.preview()
    caFillEdit.update({ color: 'high', mirror: true })
    caFillEdit.update({ brush: 60 })
    await new Promise((resolve) => setTimeout(resolve, 20))
    assert.deepEqual(doc.calls, ['preview Content-Aware Fill', 'preview Content-Aware Fill'])
    const { seed, ...last } = doc.args[1]!
    assert.equal(typeof seed, 'number')
    assert.deepEqual(last, { sample: { binary_index: 0 }, output: 'current', color: 'high', rotation: 'full', mirror: true })
    caFillEdit.cancel()
    caFillEdit.begin()
    assert.deepEqual({ ...draft(), seed: 0 }, { sampling: 'auto', output: 'current', brush: 60, color: 'high', rotation: 'full', scale: false, mirror: true, seed: 0, version: 0 })
    caFillEdit.update({ brush: 40, color: 'default', rotation: 'none', mirror: false })
    caFillEdit.cancel()
    store.set({ docs: [], activeDoc: null, status: '', notice: null })
  })
  test('a sampling area painted beyond the default context widens the fill context to reach it', async () => {
    const doc = fakeDoc(SEL)
    open(doc)
    caFillEdit.begin()
    caFillEdit.preview()
    caFillEdit.paintSample(190, 50, true)
    caFillEdit.preview()
    caFillEdit.cancel()
    await new Promise((resolve) => setTimeout(resolve, 20))
    assert.equal(doc.args[0]!.context, undefined)
    assert.equal(doc.args[1]!.context, 140)
    store.set({ docs: [], activeDoc: null, status: '', notice: null })
  })
})
