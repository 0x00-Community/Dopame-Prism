import assert from 'node:assert/strict'
import { afterEach, describe, test } from 'node:test'
import { closeSession, loadSticky, openSession } from '../dialogMemory.ts'
import { loadMacros } from './macroStore.ts'
import { store } from '../store.ts'

const items = new Map<string, string>()
const fake = { getItem: (k: string) => items.get(k) ?? null, setItem: (k: string, v: string) => void items.set(k, v) }

const LEGACY_SLOTS = ['rough_pastels', { charcoal: [5, 2, 70], texturizer: [150, 30, 2] }, true, [37, 116, 255], [{ effect: 'rough_pastels', art: [30, 15, 40], visible: true }], 0]
const KEYED_SLOTS = [
  'rough_pastels',
  { charcoal: { thickness: 5, detail: 2, balance: 70 }, texturizer: { scaling: 150, relief: 30, texture: 2 } },
  true,
  [37, 116, 255],
  [{ effect: 'rough_pastels', art: { stroke_length: 30, stroke_detail: 15, relief: 40 }, visible: true }],
  0,
]

const LEGACY_ACTIONS = [
  {
    id: 'default',
    name: 'Default Actions',
    expanded: true,
    macros: [
      {
        id: 'amx7he9526',
        name: 'Action 3',
        expanded: true,
        steps: [
          { id: 'smx7hei227', label: 'Rough Pastels', enabled: true, expanded: false, cmd: { kind: 'filter', filter: { kind: 'rough_pastels', radius: 1, art: [30, 15, 40] } } },
          { id: 'smx7hei228', label: 'Unsharp Mask', enabled: true, expanded: false, cmd: { kind: 'filter', filter: { kind: 'unsharp_mask', radius: 1, amount: 0.5, threshold: 2 } } },
        ],
      },
    ],
  },
]

describe('stored filter gallery values', () => {
  afterEach(() => {
    items.clear()
    Reflect.deleteProperty(globalThis, 'localStorage')
  })

  test('remembered dialog slots from an earlier version are migrated and saved back once', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })
    items.set('dopame.dialog.filterGallery', JSON.stringify(LEGACY_SLOTS))
    const session = openSession('filterGallery', true)
    closeSession(session)
    assert.deepEqual(session.stored, KEYED_SLOTS)
    assert.deepEqual(JSON.parse(items.get('dopame.dialog.filterGallery')!), KEYED_SLOTS)
  })

  test('smart filter slots from an earlier version are migrated when they seed the dialog', () => {
    loadSticky('filterGallery', LEGACY_SLOTS)
    const session = openSession('filterGallery', false)
    closeSession(session)
    assert.deepEqual(session.stored, KEYED_SLOTS)
  })

  test('stored actions from an earlier version are migrated and saved back', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })
    items.set('dopame-prism.actions.v1', JSON.stringify(LEGACY_ACTIONS))
    loadMacros()
    const steps = store.state.macros[0]!.macros[0]!.steps
    assert.deepEqual(steps[0]!.cmd, { kind: 'filter', filter: { kind: 'rough_pastels', radius: 1, art: { stroke_length: 30, stroke_detail: 15, relief: 40 } } })
    assert.deepEqual(steps[1]!.cmd, LEGACY_ACTIONS[0]!.macros[0]!.steps[1]!.cmd)
    assert.deepEqual(JSON.parse(items.get('dopame-prism.actions.v1')!), store.state.macros)
    const saved = items.get('dopame-prism.actions.v1')
    loadMacros()
    assert.equal(items.get('dopame-prism.actions.v1'), saved)
  })
})
