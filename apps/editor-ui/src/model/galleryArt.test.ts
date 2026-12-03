import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { EFFECTS, type Effect } from './filterGallery.ts'
import { filterArgs } from './filterArgs.ts'
import { galleryLayers, galleryRows, galleryValues, migrateGalleryFilter, migrateGallerySlots } from './galleryArt.ts'

const LEGACY_VALUES: Record<string, number[]> = {
  colored_pencil: [4, 8, 25], cutout: [4, 4, 2], dry_brush: [2, 8, 1], film_grain: [4, 0, 10], fresco: [2, 8, 1], neon_glow: [5, 15, 0],
  paint_daubs: [8, 7, 0], palette_knife: [25, 3, 0], plastic_wrap: [15, 9, 7], poster_edges: [2, 1, 2], rough_pastels: [30, 15, 40],
  smudge_stick: [2, 0, 10], sponge: [2, 12, 5], underpainting: [6, 16, 4], watercolor: [9, 1, 1], accented_edges: [2, 38, 5],
  angled_strokes: [50, 15, 3], crosshatch: [9, 6, 1], dark_strokes: [5, 6, 2], ink_outlines: [4, 20, 10], spatter: [10, 5, 0],
  sprayed_strokes: [12, 7, 0], sumi_e: [10, 2, 16], diffuse_glow: [6, 10, 15], glass: [5, 3, 100], ocean_ripple: [9, 9, 0], bas_relief: [13, 3, 0],
  chalk_charcoal: [6, 6, 1], charcoal: [5, 2, 70], chrome: [4, 7, 0], conte_crayon: [11, 7, 0], graphic_pen: [15, 50, 0],
  halftone_pattern: [1, 5, 0], note_paper: [25, 10, 11], photocopy: [7, 8, 0], plaster: [20, 2, 4], reticulation: [12, 40, 5], stamp: [25, 5, 0],
  torn_edges: [25, 11, 17], water_paper: [15, 60, 80], craquelure: [15, 6, 9], grain: [40, 50, 0], mosaic_tiles: [12, 3, 9], patchwork: [4, 8, 0],
  stained_glass: [10, 4, 3], texturizer: [150, 30, 2], glowing_edges: [2, 6, 5],
}

const LEGACY_SLOTS: unknown[] = ['rough_pastels', LEGACY_VALUES, true, [37, 116, 255], [{ effect: 'rough_pastels', art: [30, 15, 40], visible: true }], 0]

describe('filter gallery values', () => {
  test('legacy arrays decode by row position and match the keyed form', () => {
    assert.deepEqual(galleryValues('rough_pastels', [30, 15, 40]), { stroke_length: 30, stroke_detail: 15, relief: 40 })
    assert.deepEqual(galleryValues('texturizer', [150, 30, 2]), { scaling: 150, relief: 30, texture: 2 })
    assert.deepEqual(galleryValues('charcoal', [5, 2, 70]), { thickness: 5, detail: 2, balance: 70 })
    for (const e of EFFECTS) {
      const legacy = e.rows.map((r) => r.max)
      const keyed = Object.fromEntries(e.rows.map((r) => [r.key, r.max]))
      assert.deepEqual(galleryValues(e.id, legacy), keyed, e.id)
      assert.deepEqual(galleryValues(e.id, [...legacy, 99]), keyed, e.id)
    }
  })

  test('missing, non-numeric and unknown values fall back to the defaults', () => {
    for (const e of EFFECTS) {
      assert.deepEqual(galleryValues(e.id, undefined), e.defaults, e.id)
      assert.deepEqual(galleryValues(e.id, 'x'), e.defaults, e.id)
      assert.deepEqual(galleryValues(e.id, { nope: 1 }), e.defaults, e.id)
    }
    assert.deepEqual(galleryValues('rough_pastels', [30, null]), { stroke_length: 30, stroke_detail: 4, relief: 20 })
    assert.deepEqual(galleryValues('rough_pastels', { relief: Number.NaN, stroke_detail: 9 }), { stroke_length: 6, stroke_detail: 9, relief: 20 })
  })

  test('worker arguments are the same for legacy arrays and keyed values', () => {
    const colors = { foreground: [200, 40, 60] as [number, number, number], background: [240, 228, 200] as [number, number, number] }
    for (const e of EFFECTS) {
      const legacy = e.rows.map((r) => Math.round((r.min + r.max) / 2))
      const keyed = galleryValues(e.id, legacy)
      const a = filterArgs({ kind: e.id, radius: 1, art: legacy as unknown as Record<string, number>, ...colors })
      const b = filterArgs({ kind: e.id, radius: 1, art: keyed, ...colors })
      assert.equal(JSON.stringify(a), JSON.stringify(b), e.id)
      assert.deepEqual(Object.keys(a).slice(0, e.rows.length + 1), ['kind', ...e.rows.map((r) => r.key)], e.id)
    }
  })

  test('rows show option names for dropdown values', () => {
    assert.deepEqual(galleryRows('texturizer', [150, 30, 2]), [
      { label: 'Scaling', value: 150 },
      { label: 'Relief', value: 30 },
      { label: 'Texture', value: 'Canvas' },
    ])
  })
})

describe('stored filter gallery data', () => {
  test('a stored filter with a legacy array is rewritten by key; other filters are kept', () => {
    assert.deepEqual(migrateGalleryFilter({ kind: 'rough_pastels', radius: 1, art: [30, 15, 40] as unknown as Record<string, number> }), {
      kind: 'rough_pastels',
      radius: 1,
      art: { stroke_length: 30, stroke_detail: 15, relief: 40 },
    })
    const keyed = { kind: 'charcoal', radius: 1, art: { thickness: 5, detail: 2, balance: 70 } } as const
    assert.equal(migrateGalleryFilter(keyed), keyed)
    const blur = { kind: 'gaussian_blur', radius: 4 } as const
    assert.equal(migrateGalleryFilter(blur), blur)
  })

  test('dialog slots recorded on main migrate to keyed values and stay stable', () => {
    const slots = migrateGallerySlots(LEGACY_SLOTS)
    const values = slots[1] as Record<Effect, Record<string, number>>
    assert.equal(Object.keys(values).length, Object.keys(LEGACY_VALUES).length)
    for (const [effect, legacy] of Object.entries(LEGACY_VALUES)) assert.deepEqual(values[effect as Effect], galleryValues(effect as Effect, legacy), effect)
    assert.deepEqual(values.charcoal, { thickness: 5, detail: 2, balance: 70 })
    assert.deepEqual(values.texturizer, { scaling: 150, relief: 30, texture: 2 })
    assert.deepEqual(slots[4], [{ effect: 'rough_pastels', art: { stroke_length: 30, stroke_detail: 15, relief: 40 }, visible: true }])
    assert.deepEqual(slots.slice(0, 1), LEGACY_SLOTS.slice(0, 1))
    assert.deepEqual(slots.slice(2, 4), LEGACY_SLOTS.slice(2, 4))
    assert.equal(slots[5], 0)
    assert.deepEqual(migrateGallerySlots(slots), slots)
  })

  test('layers are normalized and unknown entries dropped', () => {
    assert.deepEqual(galleryLayers([{ effect: 'charcoal', art: [5, 2, 70] }, { effect: 'nope', art: [] }, 3, { effect: 'texturizer', visible: false }]), [
      { effect: 'charcoal', art: { thickness: 5, detail: 2, balance: 70 }, visible: true },
      { effect: 'texturizer', art: { scaling: 100, relief: 4, texture: 2 }, visible: false },
    ])
    assert.deepEqual(galleryLayers(null), [])
  })
})
