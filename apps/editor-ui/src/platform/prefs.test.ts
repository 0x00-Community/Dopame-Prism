import assert from 'node:assert/strict'
import { afterEach, describe, test } from 'node:test'
import { appearanceAttributes, DEFAULT_PREFS, loadPrefs, pasteboardOf, stepTheme, THEMES } from './prefs.ts'

const saved = new Map<string, string>()
const storage = { getItem: (k: string) => saved.get(k) ?? null, setItem: (k: string, v: string) => void saved.set(k, v) }

describe('interface preferences', () => {
  afterEach(() => {
    saved.clear()
    Reflect.deleteProperty(globalThis, 'localStorage')
  })

  test('the four PS colour themes run darkest to lightest', () => {
    assert.deepEqual(
      THEMES.map((t) => t.id),
      ['proDark', 'medium', 'lightGray', 'light'],
    )
    assert.deepEqual(
      THEMES.map((t) => t.panel),
      ['#323232', '#535353', '#b8b8b8', '#f0f0f0'],
    )
  })

  test('⇧F1 / ⇧F2 step one theme and stop at the ends', () => {
    assert.equal(stepTheme('proDark', -1), 'proDark')
    assert.equal(stepTheme('proDark', 1), 'medium')
    assert.equal(stepTheme('lightGray', -1), 'medium')
    assert.equal(stepTheme('light', 1), 'light')
  })

  test('the Default pasteboard follows the theme, the others do not', () => {
    assert.deepEqual(pasteboardOf({ ...DEFAULT_PREFS, theme: 'medium' }), [40, 40, 40])
    assert.deepEqual(pasteboardOf({ ...DEFAULT_PREFS, theme: 'light' }), [214, 214, 214])
    assert.deepEqual(pasteboardOf({ ...DEFAULT_PREFS, theme: 'light', pasteboard: 'black' }), [0, 0, 0])
    assert.deepEqual(pasteboardOf({ ...DEFAULT_PREFS, theme: 'light', pasteboard: 'custom', pasteboardCustom: [1, 2, 3] }), [1, 2, 3])
  })

  test('theme and font size persist and bad values fall back', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: storage, configurable: true })
    saved.set('dopame.prefs', JSON.stringify({ theme: 'lightGray', uiFont: 'large' }))
    const p = loadPrefs()
    assert.equal(p.theme, 'lightGray')
    assert.equal(p.uiFont, 'large')
    saved.set('dopame.prefs', JSON.stringify({ theme: 'solarized', uiFont: 12 }))
    assert.equal(loadPrefs().theme, DEFAULT_PREFS.theme)
    assert.equal(loadPrefs().uiFont, DEFAULT_PREFS.uiFont)
  })

  test('the defaults need no root attributes', () => {
    assert.deepEqual(appearanceAttributes(DEFAULT_PREFS), { 'data-theme': null, 'data-ui-font': null })
    assert.deepEqual(appearanceAttributes({ theme: 'light', uiFont: 'medium' }), { 'data-theme': 'light', 'data-ui-font': 'medium' })
  })
})
