import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { FontFace, FontFamily } from './types.ts'
import {
  CLASSIC_STYLES,
  FALLBACK_FAMILIES,
  cssFont,
  fallbackFamilies,
  findFamily,
  fontMenuKey,
  pickStyle,
  searchFamilies,
  styleTraits,
  stylesOf,
  visibleRows,
} from './fontMenu.ts'

const face = (style: string, weight: number, italic = false, stretch = 100): FontFace => ({ style, postscript: style.replace(/\s/g, ''), weight, italic, stretch })

const avenir: FontFamily = {
  family: 'Avenir Next',
  styles: [face('Ultra Light', 100), face('Regular', 400), face('Italic', 400, true), face('Medium', 500), face('Demi Bold', 600), face('Bold', 700), face('Heavy', 800)],
}
const futura: FontFamily = { family: 'Futura', styles: [face('Medium', 500), face('Medium Italic', 500, true), face('Bold', 700), face('Condensed ExtraBold', 900, false, 90)] }
const hiragino: FontFamily = { family: 'Hiragino Sans', styles: [face('W3', 300), face('W6', 600), face('W8', 800)] }
const families: readonly FontFamily[] = [
  { family: 'American Typewriter', styles: [face('Regular', 400)] },
  { family: 'Arial', styles: [face('Regular', 400)] },
  avenir,
  { family: 'Avenir Next Condensed', styles: [face('Regular', 400, false, 75)] },
  futura,
  { family: 'Helvetica Neue', styles: [face('Regular', 400)] },
  hiragino,
  { family: 'Noto Sans Avestan', styles: [face('Regular', 400)] },
  { family: 'PingFang SC', styles: [face('Regular', 400)] },
]

describe('font family search', () => {
  test('an empty query lists every family in order', () => {
    assert.equal(searchFamilies(families, '  '), families)
  })

  test('prefix matches come first, then word starts, then substrings, then matches without spaces', () => {
    assert.deepEqual(
      searchFamilies(families, 'ave').map((f) => f.family),
      ['Avenir Next', 'Avenir Next Condensed', 'Noto Sans Avestan'],
    )
    assert.deepEqual(
      searchFamilies(families, 'NEXT').map((f) => f.family),
      ['Avenir Next', 'Avenir Next Condensed'],
    )
    assert.deepEqual(
      searchFamilies(families, 'ica').map((f) => f.family),
      ['American Typewriter', 'Helvetica Neue'],
    )
    assert.deepEqual(
      searchFamilies(families, 'avenirnext c').map((f) => f.family),
      ['Avenir Next Condensed'],
    )
    assert.deepEqual(searchFamilies(families, 'zapfino'), [])
  })

  test('families are found case-insensitively', () => {
    assert.equal(findFamily(families, 'futura'), futura)
    assert.equal(findFamily(families, 'Futura Std'), undefined)
  })
})

describe('font styles', () => {
  test('a listed family offers its own styles, an unknown family the four classic ones', () => {
    assert.deepEqual(
      stylesOf(families, 'avenir next').map((f) => f.style),
      avenir.styles.map((f) => f.style),
    )
    assert.deepEqual(
      stylesOf(families, 'Zapfino').map((f) => f.style),
      CLASSIC_STYLES,
    )
  })

  test('changing family keeps the style when the new family has it, else picks the nearest weight and slant', () => {
    assert.equal(pickStyle(avenir.styles, 'bold'), 'Bold')
    assert.equal(pickStyle(futura.styles, 'Regular'), 'Medium')
    assert.equal(pickStyle(futura.styles, 'Italic'), 'Medium Italic')
    assert.equal(pickStyle(futura.styles, 'Heavy'), 'Bold')
    assert.equal(pickStyle(hiragino.styles, 'Bold'), 'W6')
    assert.equal(pickStyle(hiragino.styles, 'Black'), 'W8')
    assert.equal(pickStyle(hiragino.styles, 'Regular'), 'W3')
    assert.equal(pickStyle(avenir.styles, 'W6'), 'Demi Bold')
    assert.equal(pickStyle([], 'Light'), 'Light')
  })

  test('style names map to CSS weights and slant', () => {
    const cases: readonly (readonly [string, number, boolean])[] = [
      ['Regular', 400, false],
      ['Ultra Light Italic', 200, true],
      ['UltraLight', 200, false],
      ['Thin', 100, false],
      ['Light', 300, false],
      ['Medium', 500, false],
      ['Demi Bold', 600, false],
      ['Semibold Oblique', 600, true],
      ['Bold', 700, false],
      ['ExtraBold', 800, false],
      ['Heavy', 800, false],
      ['Black', 900, false],
      ['Condensed Black', 900, false],
      ['W3', 300, false],
      ['Book', 400, false],
    ]
    for (const [style, weight, italic] of cases) assert.deepEqual(styleTraits(style), { weight, italic }, style)
  })

  test('the preview font uses the face weight, slant and width', () => {
    assert.deepEqual(cssFont('Avenir Next Condensed', 'Regular', face('Regular', 400, false, 75)), {
      fontFamily: '"Avenir Next Condensed"',
      fontWeight: 400,
      fontStyle: 'normal',
      fontStretch: '75%',
    })
    assert.deepEqual(cssFont('X "Y"', 'Bold Italic'), { fontFamily: '"X \\"Y\\""', fontWeight: 700, fontStyle: 'italic', fontStretch: '100%' })
  })

  test('the fallback list is the old nine families with the classic styles', () => {
    const f = fallbackFamilies()
    assert.deepEqual(
      f.map((x) => x.family),
      FALLBACK_FAMILIES,
    )
    assert.ok(f.every((x) => x.styles.map((s) => s.style).join() === CLASSIC_STYLES.join()))
  })
})

describe('font menu keys and rows', () => {
  test('arrows move inside the list without wrapping, pages move by a screen, Enter chooses and Escape closes', () => {
    assert.deepEqual(fontMenuKey('ArrowDown', 5, null), { kind: 'move', to: 0 })
    assert.deepEqual(fontMenuKey('ArrowUp', 5, null), { kind: 'move', to: 4 })
    assert.deepEqual(fontMenuKey('ArrowDown', 5, 4), { kind: 'move', to: 4 })
    assert.deepEqual(fontMenuKey('ArrowUp', 5, 0), { kind: 'move', to: 0 })
    assert.deepEqual(fontMenuKey('PageDown', 50, 3, 14), { kind: 'move', to: 17 })
    assert.deepEqual(fontMenuKey('PageUp', 50, 3, 14), { kind: 'move', to: 0 })
    assert.deepEqual(fontMenuKey('PageDown', 50, null, 14), { kind: 'move', to: 13 })
    assert.deepEqual(fontMenuKey('Enter', 5, 2), { kind: 'choose', at: 2 })
    assert.deepEqual(fontMenuKey('Enter', 5, null), { kind: 'none' })
    assert.deepEqual(fontMenuKey('Escape', 0, null), { kind: 'close' })
    assert.deepEqual(fontMenuKey('ArrowDown', 0, null), { kind: 'none' })
    assert.deepEqual(fontMenuKey('a', 5, 1), { kind: 'none' })
  })

  test('only the rows in view plus a margin are rendered', () => {
    assert.deepEqual(visibleRows(0, 336, 24, 246), { start: 0, end: 20 })
    assert.deepEqual(visibleRows(2400, 336, 24, 246), { start: 94, end: 120 })
    assert.deepEqual(visibleRows(5600, 336, 24, 246), { start: 227, end: 246 })
    assert.deepEqual(visibleRows(0, 336, 24, 3), { start: 0, end: 3 })
  })
})
