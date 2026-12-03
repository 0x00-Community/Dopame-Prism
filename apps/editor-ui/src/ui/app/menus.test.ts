import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { commands, menuCommand, menuShortcut } from './menus.ts'
import { parseKeys } from './shortcuts.ts'
import { store } from '../../state/store.ts'
import { fileMenu } from './menus/file.ts'
import { imageMenu } from './menus/image.ts'
import { layerMenu } from './menus/layer.ts'
import type { AppState } from '../../state/store.ts'
import type { MenuContext, MenuItem } from './menus/types.ts'

const key = (code: string, mods: { meta?: boolean; shift?: boolean } = {}) =>
  ({ code, key: code.slice(3).toLowerCase(), metaKey: !!mods.meta, ctrlKey: false, altKey: false, shiftKey: !!mods.shift }) as unknown as KeyboardEvent

describe('menu shortcuts', () => {
  test('⌘J is Layer via Copy and ⇧⌘J Layer via Cut, as in Photoshop', () => {
    assert.equal(menuShortcut(key('KeyJ', { meta: true }))?.label, 'Layer via Copy')
    assert.equal(menuShortcut(key('KeyJ', { meta: true, shift: true }))?.label, 'Layer via Cut')
    assert.equal(commands().find((c) => c.path === 'Layer>Duplicate Layer')?.keys, undefined)
  })

  test('no two default commands share a shortcut, except the two entries of New Layer', () => {
    const seen = new Map<string, string[]>()
    for (const c of commands()) {
      const combo = c.defaultKeys ? parseKeys(c.defaultKeys) : null
      if (!combo) continue
      const id = JSON.stringify(combo)
      seen.set(id, [...(seen.get(id) ?? []), c.path])
    }
    const shared = [...seen.values()].filter((paths) => paths.length > 1)
    assert.deepEqual(shared, [['Layer>New Layer', 'Layer>New>Layer…']])
  })

  test('commands() keeps its list until the store or the active document changes', () => {
    const first = commands()
    assert.equal(commands(), first)
    store.set({ shortcuts: { ...store.state.shortcuts } })
    const second = commands()
    assert.notEqual(second, first)
    assert.deepEqual(
      second.map((c) => [c.path, c.keys, c.item.disabled]),
      first.map((c) => [c.path, c.keys, c.item.disabled]),
    )
  })
})

describe('command ids', () => {
  test('every menu command has an id, and no two commands share one', () => {
    const ids = commands().map((c) => c.id)
    assert.ok(ids.length > 400)
    for (const c of commands()) assert.match(c.id, /^(file|edit|image|layer|type|select|filter|view|window|panels|help)(\.[A-Za-z0-9_]+)+$/, c.path)
    assert.deepEqual(
      ids.filter((id, i) => ids.indexOf(id) !== i),
      [],
    )
  })

  test('menuCommand finds each command by its id', () => {
    for (const c of commands()) assert.equal(menuCommand(c.id), c.item)
    assert.equal(menuCommand('Edit>Undo'), null)
    assert.equal(menuCommand('edit.undo')?.label, 'Undo')
    assert.equal(menuCommand('filter.blur.gaussianBlur')?.label, 'Gaussian Blur…')
  })
})

describe('File menu while a workspace is open', () => {
  test('New, Open, Close and Close All are disabled while Field Blur is open, as in Photoshop', () => {
    const enabled = () => {
      const items = fileMenu({ hasDoc: true, s: store.state } as MenuContext).filter((e): e is MenuItem => e !== 'separator')
      return Object.fromEntries(['file.new', 'file.open', 'file.close', 'file.closeAll', 'file.save'].map((id) => [id, items.find((e) => e.id === id)?.disabled !== true]))
    }
    assert.deepEqual(enabled(), { 'file.new': true, 'file.open': true, 'file.close': true, 'file.closeAll': true, 'file.save': true })
    store.set({ fieldBlur: { pins: [], selected: 0 } })
    assert.deepEqual(enabled(), { 'file.new': false, 'file.open': false, 'file.close': false, 'file.closeAll': false, 'file.save': true })
    store.set({ fieldBlur: null })
  })

  test('Duplicate, Edit Contents, Batch and the other automation commands that make documents are disabled too', () => {
    const doc = { id: 'a', snapshot: { width: 8, height: 8, name: 'a' }, layers: [], selectedTop: [], selectedIds: [], activeLayer: { id: 'so', kind: 'smart', name: 'so' } }
    store.set({ docs: [doc] as unknown as AppState['docs'], activeDoc: 'a', docUi: {} })
    const ids = [
      'image.duplicate',
      'layer.smartObjects.editContents',
      'file.automate.batch',
      'file.automate.contactSheetII',
      'file.automate.photomerge',
      'file.automate.mergeToHDRPro',
      'file.automate.cropAndStraightenPhotos',
      'file.scripts.loadFilesIntoStack',
    ]
    const flat = (entries: readonly (MenuItem | 'separator')[]): MenuItem[] =>
      entries.flatMap((e) => (e === 'separator' ? [] : [e, ...flat(e.items ?? [])]))
    const enabled = () => {
      const ctx = { hasDoc: true, s: store.state } as MenuContext
      const items = flat([...fileMenu(ctx), ...imageMenu(ctx), ...layerMenu(ctx)])
      return ids.filter((id) => items.find((e) => e.id === id)?.disabled === false || items.find((e) => e.id === id)?.disabled === undefined)
    }
    assert.deepEqual(enabled(), ids)
    store.set({ fieldBlur: { pins: [], selected: 0 } })
    assert.deepEqual(enabled(), [])
    store.set({ fieldBlur: null, docs: [], activeDoc: null })
  })
})
