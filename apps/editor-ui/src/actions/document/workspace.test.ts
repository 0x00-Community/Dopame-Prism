import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { workspaceOpen } from '../core/modal.ts'
import { closeAll, closeDocument, closeOthers, newDocument } from './documents.ts'
import { openImage } from './files.ts'

function fake(id: string, calls: string[]): DocumentSession {
  return { id, modified: false, snapshot: { width: 8, height: 8, name: id }, close: () => calls.push(`close ${id}`) } as unknown as DocumentSession
}

const fieldBlur = { pins: [{ x: 1, y: 1, blur: 15 }], selected: 0 }
const caFill = { sampling: 'auto', output: 'current', brush: 40, seed: 1, version: 0 } as const

describe('document commands while the Blur Gallery or Content-Aware Fill is open', () => {
  test('New, Open, Close, Close All and Close Others refuse and leave the workspace open', async () => {
    for (const open of [{ fieldBlur }, { caFill }, { iris: { x: 1 } }, { tiltShift: { y: 1 } }]) {
      const calls: string[] = []
      const docs = [fake('a', calls), fake('b', calls)]
      store.set({ docs: docs as AppState['docs'], activeDoc: 'a', docUi: {}, notice: null, status: '', ...open } as Partial<AppState>)
      const name = workspaceOpen()
      assert.ok(name)
      assert.equal(await closeDocument('b'), false)
      assert.equal(await closeDocument(), false)
      await closeAll()
      await closeOthers('a')
      await newDocument('X', 8, 8, 'white')
      await openImage()
      assert.deepEqual(calls, [])
      assert.equal(store.state.docs.length, 2)
      assert.equal(store.state.activeDoc, 'a')
      assert.equal(workspaceOpen(), name)
      assert.match(store.state.notice?.text ?? '', new RegExp(`Could not open a document while ${name} is open`))
      store.set({ fieldBlur: null, caFill: null, iris: null, tiltShift: null })
    }
  })

  test('without the workspace the same commands close documents as before', async () => {
    const calls: string[] = []
    store.set({ docs: [fake('a', calls), fake('b', calls), fake('c', calls)] as AppState['docs'], activeDoc: 'a', docUi: {}, notice: null })
    assert.equal(workspaceOpen(), null)
    assert.equal(await closeDocument('b'), true)
    await closeOthers('a')
    assert.deepEqual(calls, ['close b', 'close c'])
    await closeAll()
    assert.deepEqual(store.state.docs, [])
    assert.equal(store.state.activeDoc, null)
  })
})
