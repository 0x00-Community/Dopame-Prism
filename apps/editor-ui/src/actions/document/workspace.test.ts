import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { switchDocument, transformOpen, workspaceOpen } from '../core/modal.ts'
import { closeAll, closeDocument, closeOthers, duplicateDocument, editSmartContents, newDocument } from './documents.ts'
import { openImage } from './files.ts'
import { cropAndStraighten } from '../image/cropStraighten.ts'
import { contactSheet } from '../automate/contactSheet.ts'
import { photomerge } from '../automate/photomerge.ts'
import { mergeToHdr } from '../automate/mergeHdr.ts'
import { loadFilesIntoStack } from '../automate/loadStack.ts'
import { runBatch } from '../automate/batch.ts'
import { play } from '../automate/macros.ts'

function fake(id: string, calls: string[]): DocumentSession {
  return {
    id,
    modified: false,
    snapshot: { width: 8, height: 8, name: id },
    activeLayer: { id: 'so', kind: 'smart', name: 'so' },
    close: () => calls.push(`close ${id}`),
    readSmartSource: () => (calls.push(`read ${id}`), Promise.reject(new Error('read'))),
    idle: () => (calls.push(`idle ${id}`), Promise.reject(new Error('idle'))),
  } as unknown as DocumentSession
}

const fieldBlur = { pins: [{ x: 1, y: 1, blur: 15 }], selected: 0 }
const caFill = { sampling: 'auto', output: 'current', brush: 40, color: 'default', rotation: 'none', scale: false, mirror: false, seed: 1, version: 0 } as const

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

  test('Duplicate, Edit Contents, Crop and Straighten and the automation commands refuse before doing anything', async () => {
    const macro = { id: 'm', name: 'M', expanded: false, steps: [] }
    const macros = [{ id: 's', name: 'S', expanded: false, macros: [macro] }]
    const sheet = { width: 8, height: 8, columns: 1, rows: 1, acrossFirst: true, spacing: 0, captions: false, fontSize: 12, flatten: false }
    const runs: readonly (readonly [string, () => Promise<unknown>])[] = [
      ['duplicate a document', duplicateDocument],
      ['open smart object contents', editSmartContents],
      ['crop and straighten photos', cropAndStraighten],
      ['make a contact sheet', () => contactSheet(sheet)],
      ['run Photomerge', () => photomerge({ layout: 'auto', sources: [], blend: true, vignette: false, distortion: false, fill: false })],
      ['merge to HDR', () => mergeToHdr(true, false)],
      ['load files into a stack', () => loadFilesIntoStack(false)],
      ['run a batch', () => runBatch({ setId: 's', macroId: 'm', source: 'open', destination: 'none', format: 'png', quality: 90, errors: 'stop' })],
      ['play an action', play],
    ]
    for (const [verb, run] of runs) {
      const calls: string[] = []
      store.set({ docs: [fake('a', calls)] as AppState['docs'], activeDoc: 'a', docUi: {}, notice: null, status: '', fieldBlur, macros, macroSelection: { set: 's', macro: 'm' } } as Partial<AppState>)
      await run()
      assert.deepEqual(calls, [], verb)
      assert.equal(store.state.docs.length, 1, verb)
      assert.equal(store.state.macroPlaying, null, verb)
      assert.deepEqual(store.state.fieldBlur, fieldBlur, verb)
      assert.equal(store.state.notice?.text, `Could not ${verb} while Field Blur is open. Apply or cancel it first.`)
    }
    store.set({ fieldBlur: null, macros: [], macroSelection: null })
  })

  test('Play refuses while Free Transform or another transform mode is open, as Photoshop disables it', async () => {
    const macro = { id: 'm', name: 'M', expanded: false, steps: [] }
    const macros = [{ id: 's', name: 'S', expanded: false, macros: [macro] }]
    const transform = { layerId: 'l' } as unknown as AppState['transform']
    const cases: readonly (readonly [Partial<AppState>, string])[] = [
      [{ transform }, 'Free Transform'],
      [{ transform: { ...transform!, outline: true } }, 'Transform Selection'],
      [{ warp: { layerId: 'l' } as unknown as AppState['warp'] }, 'Warp'],
      [{ puppet: { layerId: 'l' } as unknown as AppState['puppet'] }, 'Puppet Warp'],
      [{ perspWarp: { layerId: 'l', mode: 'layout', planes: [] } }, 'Perspective Warp'],
    ]
    for (const [open, name] of cases) {
      const calls: string[] = []
      store.set({ docs: [fake('a', calls)] as AppState['docs'], activeDoc: 'a', docUi: {}, notice: null, status: '', macros, macroSelection: { set: 's', macro: 'm' }, ...open } as Partial<AppState>)
      assert.equal(transformOpen(), name)
      assert.equal(workspaceOpen(), null)
      await play()
      assert.deepEqual(calls, [], name)
      assert.equal(store.state.macroPlaying, null, name)
      assert.equal(store.state.notice?.text, `Could not play an action while ${name} is open. Apply or cancel it first.`)
      store.set({ transform: null, warp: null, puppet: null, perspWarp: null })
    }
    assert.equal(transformOpen(), null)
    store.set({ macros: [], macroSelection: null })
  })

  test('without the workspace Duplicate, Edit Contents and Crop and Straighten go ahead', async () => {
    const calls: string[] = []
    store.set({ docs: [fake('a', calls)] as AppState['docs'], activeDoc: 'a', docUi: {}, notice: null, status: '' })
    await editSmartContents()
    await cropAndStraighten()
    assert.deepEqual(calls, ['read a', 'idle a'])
    assert.equal(workspaceOpen(), null)
  })

  test('Select and Mask is a workspace: switching, closing and duplicating documents refuse while it is open', async () => {
    const calls: string[] = []
    const selectMask = { tool: 'refine', mode: 'add', size: 60, strokes: [], live: null, pending: null } as const
    store.set({ docs: [fake('a', calls), fake('b', calls)] as AppState['docs'], activeDoc: 'a', docUi: {}, notice: null, status: '', selectMask })
    assert.equal(workspaceOpen(), 'Select and Mask')
    assert.equal(switchDocument('b'), false)
    assert.equal(store.state.activeDoc, 'a')
    assert.equal(await closeDocument('b'), false)
    await duplicateDocument()
    assert.deepEqual(calls, [])
    assert.deepEqual(store.state.selectMask, selectMask)
    assert.equal(store.state.notice?.text, 'Could not duplicate a document while Select and Mask is open. Apply or cancel it first.')
    store.set({ selectMask: null })
    assert.equal(switchDocument('b'), true)
    assert.equal(store.state.activeDoc, 'b')
  })

  test('an open dialog keeps the document: a tab click refuses while Color Range is up', () => {
    const calls: string[] = []
    store.set({ docs: [fake('a', calls), fake('b', calls)] as AppState['docs'], activeDoc: 'a', docUi: {}, notice: null, status: '', dialog: 'colorRange' })
    assert.equal(switchDocument('b'), false)
    assert.equal(store.state.activeDoc, 'a')
    assert.equal(store.state.dialog, 'colorRange')
    assert.equal(store.state.notice?.text, 'Could not switch documents while a dialog is open. Click OK or Cancel first.')
    store.set({ dialog: null })
    assert.equal(switchDocument('b'), true)
    assert.equal(store.state.activeDoc, 'b')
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
