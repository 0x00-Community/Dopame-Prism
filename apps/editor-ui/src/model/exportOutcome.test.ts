import { test } from 'node:test'
import assert from 'node:assert/strict'
import type { ColorProfileInfo } from './colorProfile.ts'
import { bulkOutcome, EXPORT_MAX_SIDE, exportBits, exportLogLine, exportOutcome, exportWidthLimit, narrowedNote, outcomeText, scaleFits, writtenText } from './exportOutcome.ts'

const P3: ColorProfileInfo = { name: 'Display P3', hash: 'x', tagged: true, srgb: false, to_srgb: [], curves: [] }

test('formats that hold 16 bits keep the document depth, the rest write 8', () => {
  for (const f of ['png', 'tiff', 'pgm', 'ppm', 'pam', 'raw', 'psd', 'psb'] as const) assert.equal(exportBits(f, 16), 16)
  for (const f of ['jpeg', 'gif', 'bmp', 'tga', 'pdf'] as const) assert.equal(exportBits(f, 16), 8)
  assert.equal(exportBits('svg', 16), 16)
  assert.equal(exportBits('pbm', 16), 1)
  assert.equal(exportBits('tga', 16, { tgaBits: 16 }), 5)
  assert.equal(exportBits('tga', 16, { tgaBits: 16, gray: true }), 8)
  assert.equal(exportBits('png', 8), 8)
  assert.equal(exportBits('psd', 8, { bitmap: true }), 1)
  assert.equal(exportBits('psb', 8, { bitmap: true }), 1)
})

test('the outcome names the depth, the conversion and the embedded profile before the export', () => {
  const png = exportOutcome({ format: 'png', depth: 16, profile: P3, convertSrgb: true, embedProfile: true })
  assert.deepEqual(png, { format: 'png', bits: 16, depth: 16, profile: 'sRGB IEC61966-2.1', convertedFrom: 'Display P3', narrowed: false })
  assert.equal(outcomeText(png), '16 bits per channel · Display P3 converted to sRGB · sRGB IEC61966-2.1 embedded')
  const jpeg = exportOutcome({ format: 'jpeg', depth: 16, profile: P3, convertSrgb: false, embedProfile: true })
  assert.equal(jpeg.narrowed, true)
  assert.equal(outcomeText(jpeg), '8 bits per channel (the document has 16; the format holds 8) · Display P3 embedded')
  const gif = exportOutcome({ format: 'gif', depth: 8, profile: P3, convertSrgb: false, embedProfile: true })
  assert.equal(outcomeText(gif), '8 bits per channel · no color profile embedded')
  const psd = exportOutcome({ format: 'psd', depth: 16, profile: P3, convertSrgb: true, embedProfile: true })
  assert.deepEqual(psd, { format: 'psd', bits: 16, depth: 16, profile: 'Display P3', convertedFrom: null, narrowed: false })
})

test('the receipt text says what the written file holds', () => {
  const written = { bits_per_channel: 16, channels: 'RGBA', profile: 'sRGB IEC61966-2.1', converted_from: 'Display P3' }
  assert.equal(writtenText(written), '16-bit RGBA, sRGB IEC61966-2.1 converted from Display P3')
  assert.equal(writtenText({ bits_per_channel: 8, channels: 'Indexed', profile: null, converted_from: null }), '8-bit Indexed, no color profile')
  assert.equal(writtenText(undefined), '')
})

test('the outcome names the real document depth and the written depth', () => {
  const tga = exportOutcome({ format: 'tga', depth: 8, profile: undefined, convertSrgb: false, embedProfile: false, options: { tgaBits: 16 } })
  assert.equal(outcomeText(tga), '5 bits per channel (the document has 8; the format holds 5) · no color profile embedded')
  const bitmap = exportOutcome({ format: 'psd', depth: 8, profile: undefined, convertSrgb: false, embedProfile: true, options: { bitmap: true, gray: true } })
  assert.equal(bitmap.bits, 1)
  assert.equal(bitmap.narrowed, false)
  assert.equal(outcomeText(bitmap), '1 bit per pixel · no color profile embedded')
  const pbm = exportOutcome({ format: 'pbm', depth: 16, profile: undefined, convertSrgb: false, embedProfile: false })
  assert.equal(outcomeText(pbm), '1 bit per pixel (the document has 16; the format holds 1) · no color profile embedded')
  const svg = exportOutcome({ format: 'svg', depth: 16, profile: P3, convertSrgb: true, embedProfile: false })
  assert.equal(outcomeText(svg), 'vector layers kept; other layers embedded as 16-bit PNG images · Display P3 converted to sRGB · no color profile embedded')
})

test('bulk exports declare the depth before they run', () => {
  assert.deepEqual(bulkOutcome('jpeg', null), { text: '16-bit images are written at 8 bits per channel (JPEG holds 8)', narrowed: true })
  assert.deepEqual(bulkOutcome('jpeg', [8, 16, 16]), { text: '2 of 3 images are 16-bit and are written at 8 bits per channel (JPEG holds 8)', narrowed: true })
  assert.deepEqual(bulkOutcome('jpeg', [8, 16]), { text: '1 of 2 images is 16-bit and is written at 8 bits per channel (JPEG holds 8)', narrowed: true })
  assert.deepEqual(bulkOutcome('gif', [16]), { text: 'The document is 16-bit and is written at 8 bits per channel (GIF holds 8)', narrowed: true })
  assert.deepEqual(bulkOutcome('pdf', null).narrowed, true)
  assert.deepEqual(bulkOutcome('bmp', [8, 8]), { text: '8 bits per channel', narrowed: false })
  assert.deepEqual(bulkOutcome('png', [16]), { text: '16-bit images keep 16 bits per channel', narrowed: false })
  assert.deepEqual(bulkOutcome('tiff', null).narrowed, false)
  assert.deepEqual(bulkOutcome('psd', null).narrowed, false)
})

test('each bulk file logs what it holds and whether it was narrowed', () => {
  const written = { bits_per_channel: 8, channels: 'RGB', profile: null, converted_from: null }
  const report = { preserved: [], degraded: ['16 bits per channel saved as 8 (the format holds 8)'], lost: [] }
  assert.equal(exportLogLine('a.jpg', { written, export_report: report }), '[export] wrote a.jpg: 8-bit RGB, no color profile; 16 bits per channel saved as 8 (the format holds 8)')
  assert.equal(exportLogLine('b.svg', {}), '[export] wrote b.svg')
  assert.equal(narrowedNote(0), '')
  assert.equal(narrowedNote(1), '; 1 file written at 8 bits per channel from 16-bit images')
  assert.equal(narrowedNote(3), '; 3 files written at 8 bits per channel from 16-bit images')
})

test('export sizes stay inside the worker limit on both sides', () => {
  assert.equal(exportWidthLimit(8000, 4000), EXPORT_MAX_SIDE)
  assert.equal(exportWidthLimit(4000, 8000), 8192)
  assert.equal(scaleFits(8000, 4000, 200), true)
  assert.equal(scaleFits(8000, 4000, 300), false)
  assert.equal(scaleFits(4000, 8000, 200), true)
  assert.equal(scaleFits(4000, 8000, 300), false)
  assert.equal(scaleFits(100, 100, 300), true)
  assert.equal(exportWidthLimit(12000, 12001), 16383)
  assert.equal(Math.round((16383 * 12001) / 12000), EXPORT_MAX_SIDE)
})

test('a profile within the display tolerance of sRGB is still converted on export', () => {
  const near: ColorProfileInfo = { name: 'Nearly sRGB', hash: 'n', tagged: true, srgb: true, exact_srgb: false, to_srgb: [], curves: [] }
  const o = exportOutcome({ format: 'png', depth: 16, profile: near, convertSrgb: true, embedProfile: true })
  assert.equal(o.convertedFrom, 'Nearly sRGB')
  const exact: ColorProfileInfo = { ...near, name: 'sRGB IEC61966-2.1', exact_srgb: true }
  assert.equal(exportOutcome({ format: 'png', depth: 16, profile: exact, convertSrgb: true, embedProfile: true }).convertedFrom, null)
})
