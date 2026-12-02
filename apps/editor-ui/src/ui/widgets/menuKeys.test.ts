import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { barKey, edge, findLabel, isMenuBarKey, listKey, menuKey, releaseChooses, step, TypeAhead, TYPE_AHEAD_MS, type NavEntry } from './menuKeys.ts'

const MENU: NavEntry[] = [
  { label: 'New…' },
  { label: 'Open…' },
  { label: '', separator: true },
  { label: 'Close', disabled: true },
  { label: 'Open Recent', submenu: true },
  { label: '', separator: true },
  { label: 'Revert' },
]

const MODES: NavEntry[] = ['Normal', 'Dissolve', 'Darken', 'Multiply', 'Color Burn', 'Lighten', 'Screen', 'Color Dodge'].map((label) => ({ label }))

const typed = (s: string) => () => s

describe('menu navigation', () => {
  test('arrows skip separators and wrap', () => {
    assert.equal(step(MENU, null, 1, true), 0)
    assert.equal(step(MENU, null, -1, true), 6)
    assert.equal(step(MENU, 1, 1, true), 3)
    assert.equal(step(MENU, 4, 1, true), 6)
    assert.equal(step(MENU, 6, 1, true), 0)
    assert.equal(step(MENU, 0, -1, true), 6)
  })

  test('lists stop at the ends and can skip disabled rows', () => {
    assert.equal(step(MENU, 6, 1, false), 6)
    assert.equal(step(MENU, 0, -1, false), 0)
    assert.equal(step(MENU, 1, 1, false, true), 4)
    assert.equal(edge(MENU, 'last'), 6)
    assert.equal(edge([{ label: '', separator: true }], 'first'), null)
  })

  test('menu keys map to actions', () => {
    assert.deepEqual(menuKey({ key: 'ArrowDown' }, MENU, null, false, typed('')), { kind: 'move', to: 0 })
    assert.deepEqual(menuKey({ key: 'End' }, MENU, 0, false, typed('')), { kind: 'move', to: 6 })
    assert.deepEqual(menuKey({ key: 'Enter' }, MENU, 1, false, typed('')), { kind: 'activate', at: 1 })
    assert.deepEqual(menuKey({ key: ' ' }, MENU, 4, false, typed('')), { kind: 'openSub', at: 4 })
    assert.deepEqual(menuKey({ key: 'ArrowRight' }, MENU, 4, false, typed('')), { kind: 'openSub', at: 4 })
    assert.deepEqual(menuKey({ key: 'ArrowRight' }, MENU, 1, false, typed('')), { kind: 'sibling', dir: 1 })
    assert.deepEqual(menuKey({ key: 'ArrowLeft' }, MENU, 1, false, typed('')), { kind: 'sibling', dir: -1 })
    assert.deepEqual(menuKey({ key: 'ArrowLeft' }, MENU, 1, true, typed('')), { kind: 'closeSub' })
    assert.deepEqual(menuKey({ key: 'Escape' }, MENU, 1, true, typed('')), { kind: 'closeSub' })
    assert.deepEqual(menuKey({ key: 'Escape' }, MENU, 1, false, typed('')), { kind: 'close' })
    assert.deepEqual(menuKey({ key: 'Enter' }, MENU, null, false, typed('')), { kind: 'none' })
    assert.deepEqual(menuKey({ key: 's', metaKey: true }, MENU, 0, false, typed('s')), { kind: 'none' })
  })

  test('disabled rows can be reached but not used', () => {
    assert.deepEqual(menuKey({ key: 'ArrowDown' }, MENU, 1, false, typed('')), { kind: 'move', to: 3 })
    assert.deepEqual(menuKey({ key: 'Enter' }, MENU, 3, false, typed('')), { kind: 'activate', at: 3 })
  })
})

describe('type-ahead', () => {
  test('one letter cycles through the rows that start with it', () => {
    assert.equal(findLabel(MODES, null, 'c'), 4)
    assert.equal(findLabel(MODES, 4, 'c'), 7)
    assert.equal(findLabel(MODES, 7, 'c'), 4)
    assert.equal(findLabel(MODES, 4, 'cc'), 7)
  })

  test('a typed prefix matches from the current row', () => {
    assert.equal(findLabel(MODES, 4, 'color d'), 7)
    assert.equal(findLabel(MODES, 2, 'da'), 2)
    assert.equal(findLabel(MODES, 0, 'zz'), null)
    assert.deepEqual(menuKey({ key: 'o' }, MENU, 0, false, typed('o')), { kind: 'move', to: 1 })
  })

  test('the buffer resets after a pause', () => {
    const t = new TypeAhead()
    assert.equal(t.feed('C', 0), 'c')
    assert.equal(t.feed('o', 100), 'co')
    assert.equal(t.feed('l', 100 + TYPE_AHEAD_MS + 1), 'l')
    t.reset()
    assert.equal(t.active, false)
  })
})

describe('dropdown keys', () => {
  test('closed: Enter, Space and the arrows open on the current value', () => {
    for (const key of ['Enter', ' ', 'ArrowDown', 'ArrowUp']) assert.deepEqual(listKey({ key }, MODES, false, 3, typed('')), { kind: 'open', to: 3 })
    assert.deepEqual(listKey({ key: 'ArrowDown', altKey: true }, MODES, false, 3, typed('')), { kind: 'open', to: 3 })
    assert.deepEqual(listKey({ key: 'b' }, MODES, false, 3, typed('b')), { kind: 'none' })
    assert.deepEqual(listKey({ key: 'Escape' }, MODES, false, 3, typed('')), { kind: 'none' })
  })

  test('open: move without wrapping, choose, close', () => {
    assert.deepEqual(listKey({ key: 'ArrowDown' }, MODES, true, 7, typed('')), { kind: 'move', to: 7 })
    assert.deepEqual(listKey({ key: 'ArrowUp' }, MODES, true, 3, typed('')), { kind: 'move', to: 2 })
    assert.deepEqual(listKey({ key: 'Home' }, MODES, true, 3, typed('')), { kind: 'move', to: 0 })
    assert.deepEqual(listKey({ key: 'End' }, MODES, true, 3, typed('')), { kind: 'move', to: 7 })
    assert.deepEqual(listKey({ key: 'Enter' }, MODES, true, 5, typed('')), { kind: 'choose', at: 5 })
    assert.deepEqual(listKey({ key: ' ' }, MODES, true, 5, typed('')), { kind: 'choose', at: 5 })
    assert.deepEqual(listKey({ key: 'ArrowUp', altKey: true }, MODES, true, 5, typed('')), { kind: 'choose', at: 5 })
    assert.deepEqual(listKey({ key: 'Escape' }, MODES, true, 5, typed('')), { kind: 'close' })
    assert.deepEqual(listKey({ key: 'Tab' }, MODES, true, 5, typed('')), { kind: 'close' })
    assert.deepEqual(listKey({ key: 's' }, MODES, true, 0, typed('s')), { kind: 'move', to: 6 })
  })
})

describe('menu bar keys', () => {
  test('F10 and Control-F2 focus the menu bar', () => {
    assert.equal(isMenuBarKey({ key: 'F10', code: 'F10' }), true)
    assert.equal(isMenuBarKey({ key: 'F2', code: 'F2', ctrlKey: true }), true)
    assert.equal(isMenuBarKey({ key: 'F2', code: 'F2' }), false)
    assert.equal(isMenuBarKey({ key: 'F2', code: 'F2', shiftKey: true }), false)
    assert.equal(isMenuBarKey({ key: 'F10', code: 'F10', metaKey: true }), false)
  })

  test('left and right wrap across the titles; down opens', () => {
    assert.deepEqual(barKey({ key: 'ArrowRight' }, 9, 8, false), { kind: 'focus', to: 0 })
    assert.deepEqual(barKey({ key: 'ArrowLeft' }, 9, 0, false), { kind: 'focus', to: 8 })
    assert.deepEqual(barKey({ key: 'ArrowDown' }, 9, 2, false), { kind: 'open', at: 2, item: 'first' })
    assert.deepEqual(barKey({ key: 'ArrowUp' }, 9, 2, false), { kind: 'open', at: 2, item: 'last' })
    assert.deepEqual(barKey({ key: 'Escape' }, 9, 2, true), { kind: 'close' })
    assert.deepEqual(barKey({ key: 'Escape' }, 9, 2, false), { kind: 'leave' })
    assert.deepEqual(barKey({ key: 'b' }, 9, 2, false), { kind: 'none' })
  })
})

describe('releaseChooses', () => {
  test('the release of the press that opened the menu does not choose the item under it', () => {
    assert.equal(releaseChooses(false, { x: 100, y: 200 }, { x: 100, y: 200 }), false)
    assert.equal(releaseChooses(false, { x: 100, y: 200 }, { x: 102, y: 203 }), false)
  })
  test('press-drag-release onto an item chooses it, as in macOS context menus', () => {
    assert.equal(releaseChooses(false, { x: 100, y: 200 }, { x: 100, y: 230 }), true)
  })
  test('a click inside the open menu chooses', () => {
    assert.equal(releaseChooses(true, { x: 100, y: 200 }, { x: 100, y: 200 }), true)
  })
})
