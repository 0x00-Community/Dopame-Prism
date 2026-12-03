import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState, type CanvasMenuTarget } from '../../state/store.ts'
import type { MenuEntry } from '../widgets/popupMenu.tsx'
import { readFileSync } from 'node:fs'
import { canvasMenuFor, docTabMenuFor, type CanvasMenuModel } from './canvasMenu.tsx'
import { menuCommand } from './menus.ts'

const target: CanvasMenuTarget = { x: 10, y: 10, cssX: 100, cssY: 100, inside: true, guide: null, layers: null }

function fakeDoc(patch: { selection?: object | null } = {}): DocumentSession {
  return {
    snapshot: { width: 200, height: 100 },
    selection: patch.selection ?? null,
    layers: [
      { id: 'L1', name: 'Background' },
      { id: 'L2', name: 'Ink' },
    ],
    activeLayerId: 'L2',
  } as unknown as DocumentSession
}

function state(patch: Partial<AppState> = {}): AppState {
  return { ...store.state, ...patch }
}

function labels(model: CanvasMenuModel): string[] {
  assert.notEqual(model, 'brushPicker')
  return (model as readonly MenuEntry[]).map((e) => (e === 'separator' ? '-' : e.label))
}

function item(model: CanvasMenuModel, label: string) {
  return (model as readonly MenuEntry[]).find((e) => e !== 'separator' && e.label === label) as Exclude<MenuEntry, 'separator'> | undefined
}

describe('canvasMenuFor', () => {
  test('a pending transform shows the transform menu with the current mode checked', () => {
    const s = state({ transform: { mode: 'skew' } as unknown as AppState['transform'] })
    const model = canvasMenuFor(target, 'move', s, fakeDoc())
    assert.ok(labels(model).includes('Commit Transform'))
    assert.equal(item(model, 'Skew')?.check, true)
    assert.equal(item(model, 'Distort')?.check, false)
  })

  test('a pending crop shows Crop and Cancel; an untouched crop box does not', () => {
    const doc = fakeDoc()
    const pending = state({ tool: 'crop', crop: { x: 5, y: 0, w: 200, h: 100 } as unknown as AppState['crop'] })
    assert.deepEqual(labels(canvasMenuFor(target, 'crop', pending, doc)), ['Crop', 'Cancel'])
    const untouched = state({ tool: 'crop', crop: { x: 0, y: 0, w: 200, h: 100 } as unknown as AppState['crop'] })
    assert.notDeepEqual(canvasMenuFor(target, 'crop', untouched, doc), ['Crop', 'Cancel'])
  })

  test('text editing, guides and the layer list under the pointer', () => {
    assert.ok(labels(canvasMenuFor(target, 'type', state({ textEdit: {} as AppState['textEdit'] }), fakeDoc())).includes('Commit Text'))
    assert.equal(labels(canvasMenuFor({ ...target, guide: { axis: 'h', index: 0 } }, 'move', state(), fakeDoc()))[0], 'Edit Guide…')
    const layers = canvasMenuFor({ ...target, layers: ['L2', 'L1'] }, 'move', state(), fakeDoc())
    assert.deepEqual(labels(layers), ['Ink', 'Background'])
    assert.equal(item(layers, 'Ink')?.check, true)
    assert.equal(item(layers, 'Background')?.check, false)
    const none = canvasMenuFor({ ...target, layers: [] }, 'move', state(), fakeDoc())
    assert.deepEqual(labels(none), ['No layer under the pointer'])
    assert.equal(item(none, 'No layer under the pointer')?.disabled, true)
  })

  test('outside the canvas the pasteboard colours are offered', () => {
    assert.ok(labels(canvasMenuFor({ ...target, inside: false }, 'move', state(), fakeDoc())).includes('Custom…'))
  })

  test('view tools get the zoom menu, painting tools the brush picker', () => {
    assert.ok(labels(canvasMenuFor(target, 'hand', state(), fakeDoc())).includes('Fill Screen'))
    assert.equal(canvasMenuFor(target, 'brush', state(), fakeDoc()), 'brushPicker')
    assert.equal(canvasMenuFor(target, 'dodge', state(), fakeDoc()), 'brushPicker')
  })

  test('a selection gets the selection menu; otherwise selection tools start with Select All', () => {
    assert.ok(labels(canvasMenuFor(target, 'move', state(), fakeDoc({ selection: { x: 0, y: 0, w: 5, h: 5 } }))).includes('Make Work Path…'))
    assert.equal(labels(canvasMenuFor(target, 'marquee', state(), fakeDoc()))[0], 'Select All')
    assert.equal(labels(canvasMenuFor(target, 'move', state(), fakeDoc()))[0], 'New Layer…')
  })
})

describe('docTabMenuFor', () => {
  test('Close Others is disabled with one document', () => {
    assert.equal(item(docTabMenuFor('D1', [{ id: 'D1' }]), 'Close Others')?.disabled, true)
    assert.equal(item(docTabMenuFor('D1', [{ id: 'D1' }, { id: 'D2' }]), 'Close Others')?.disabled, false)
  })

  test('Close and Close Others are disabled while Content-Aware Fill is open', () => {
    const docs = [{ id: 'D1' }, { id: 'D2' }]
    assert.equal(item(docTabMenuFor('D1', docs), 'Close')?.disabled, false)
    store.set({ caFill: { sampling: 'auto', output: 'current', brush: 40, color: 'default', rotation: 'none', scale: false, mirror: false, seed: 1, version: 0 } })
    assert.equal(item(docTabMenuFor('D1', docs), 'Close')?.disabled, true)
    assert.equal(item(docTabMenuFor('D1', docs), 'Close Others')?.disabled, true)
    store.set({ caFill: null })
  })
})

describe('canvas menu commands', () => {
  test('every command the canvas menus take from the menu bar exists', () => {
    const source = readFileSync(new URL('./canvasMenu.tsx', import.meta.url), 'utf8')
    const ids = [...source.matchAll(/fromMenu\('([^']+)'/g)].map((m) => m[1]!)
    assert.ok(ids.length > 30)
    assert.deepEqual(
      ids.filter((id) => !menuCommand(id)),
      [],
    )
  })
})
