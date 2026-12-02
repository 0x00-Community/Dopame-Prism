import assert from 'node:assert/strict'
import { afterEach, describe, test } from 'node:test'
import { commands, menus } from './menus.ts'
import { dismissUnmappedShortcuts, loadShortcutOverrides, migrateShortcuts, saveShortcutOverrides, unmappedShortcuts } from './shortcutOverrides.ts'
import { store } from '../../state/store.ts'

const LEGACY = {
  'Edit>Free Transform': '⌃⌘T',
  'View>Proof Colors': '',
  'Image>Mode>Grayscale': '⌃⌘G',
  'Filter>Blur>Gaussian Blur…': '⌃⌥G',
  'Select>Modify>Expand…': '⌃⌥E',
  'Window>Layers': 'F9',
  'Help>About Dopame PS': '⌃F1',
  'View>Snap to Grid': '⌃⌘;',
  'Layer>Align Layers to Selection>Left Edges': '⌃⌥L',
  'Edit>Fade Brush Tool…': '⌃⌘F',
  'Filter>Gaussian Blur': '⌃⌥⌘F',
  'Layer>Merge Layers': '⌃E',
  'Layer>Merge Down': '⌥E',
  'Filter>Blur>Old Blur…': '⌃⌥O',
  'Edit>Transform>Shear': '',
}

const EXPECTED_KEYS = {
  'edit.freeTransform': '⌃⌘T',
  'view.proofColors': '',
  'image.mode.grayscale': '⌃⌘G',
  'filter.blur.gaussianBlur': '⌃⌥G',
  'select.modify.expand': '⌃⌥E',
  'window.layers': 'F9',
  'help.about': '⌃F1',
  'view.snapTo.grid': '⌃⌘;',
  'layer.align.leftEdges': '⌃⌥L',
  'edit.fade': '⌃⌘F',
  'filter.lastFilter': '⌃⌥⌘F',
  'layer.mergeDown': '⌥E',
}

const EXPECTED_UNMAPPED = {
  'Layer>Merge Layers': '⌃E',
  'Filter>Blur>Old Blur…': '⌃⌥O',
  'Edit>Transform>Shear': '',
}

const paths = () => new Map(commands().map((c) => [c.path, c.id]))

const items = new Map<string, string>()
const fake = { getItem: (k: string) => items.get(k) ?? null, setItem: (k: string, v: string) => void items.set(k, v) }

describe('shortcut override migration', () => {
  afterEach(() => {
    items.clear()
    Reflect.deleteProperty(globalThis, 'localStorage')
    dismissUnmappedShortcuts({})
    store.set({ shortcuts: {} })
  })

  test('label paths become ids; renamed, moved and relabelled items are found; the rest is reported', () => {
    const { keys, unmapped } = migrateShortcuts(LEGACY, paths())
    assert.deepEqual(keys, EXPECTED_KEYS)
    assert.deepEqual(unmapped, EXPECTED_UNMAPPED)
    for (const id of Object.keys(keys)) assert.ok(commands().some((c) => c.id === id), id)
  })

  test('loading moves dopame.shortcuts to dopame.shortcuts.v2 and keeps the old key', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })
    items.set('dopame.shortcuts', JSON.stringify(LEGACY))
    const warn = console.warn
    const warned: string[] = []
    console.warn = (m: string) => void warned.push(m)
    try {
      assert.deepEqual(loadShortcutOverrides(), EXPECTED_KEYS)
    } finally {
      console.warn = warn
    }
    assert.equal(items.get('dopame.shortcuts'), JSON.stringify(LEGACY))
    assert.deepEqual(JSON.parse(items.get('dopame.shortcuts.v2')!), { version: 2, keys: EXPECTED_KEYS, unmapped: EXPECTED_UNMAPPED })
    assert.deepEqual(unmappedShortcuts(), EXPECTED_UNMAPPED)
    assert.equal(warned.length, 1)
    assert.match(warned[0]!, /^\[shortcuts\] 3 shortcut override\(s\) from an earlier version are not applied \(.*\): Layer > Merge Layers \(⌃E\), Filter > Blur > Old Blur… \(⌃⌥O\), Edit > Transform > Shear \(no shortcut\)$/)
    items.set('dopame.shortcuts', JSON.stringify({ 'Edit>Undo': '⌃Z' }))
    assert.deepEqual(loadShortcutOverrides(), EXPECTED_KEYS)
  })

  test('saving keeps the unmapped entries until they are dismissed', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })
    items.set('dopame.shortcuts.v2', JSON.stringify({ version: 2, keys: { 'edit.undo': '⌃Z' }, unmapped: { 'Edit>Gone': '⌃G' } }))
    assert.deepEqual(loadShortcutOverrides(), { 'edit.undo': '⌃Z' })
    saveShortcutOverrides({ 'edit.redo': '⌃Y' })
    assert.deepEqual(JSON.parse(items.get('dopame.shortcuts.v2')!), { version: 2, keys: { 'edit.redo': '⌃Y' }, unmapped: { 'Edit>Gone': '⌃G' } })
    dismissUnmappedShortcuts({ 'edit.redo': '⌃Y' })
    assert.deepEqual(JSON.parse(items.get('dopame.shortcuts.v2')!), { version: 2, keys: { 'edit.redo': '⌃Y' }, unmapped: {} })
    assert.deepEqual(unmappedShortcuts(), {})
  })

  test('overrides keyed by id reach the command list and the menu bar', () => {
    store.set({ shortcuts: { 'edit.freeTransform': '⌃⌘T', 'layer.mergeDown': '⌥E', 'image.mode.grayscale': '' } })
    const keysOf = (id: string) => commands().find((c) => c.id === id)?.keys
    assert.equal(keysOf('edit.freeTransform'), '⌃⌘T')
    assert.equal(keysOf('layer.mergeDown'), '⌥E')
    assert.equal(keysOf('image.mode.grayscale'), undefined)
    const edit = menus().find(([title]) => title === 'Edit')![1]
    assert.equal(edit.find((e) => e !== 'separator' && e.label === 'Free Transform' && e.keys === '⌃⌘T') !== undefined, true)
  })
})
