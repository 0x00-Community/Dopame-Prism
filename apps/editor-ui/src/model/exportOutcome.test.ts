import { test } from 'node:test'
import assert from 'node:assert/strict'
import type { ColorProfileInfo } from './colorProfile.ts'
import { exportBits, exportOutcome, outcomeText, writtenText } from './exportOutcome.ts'

const P3: ColorProfileInfo = { name: 'Display P3', hash: 'x', tagged: true, srgb: false, to_srgb: [], curves: [] }

test('formats that hold 16 bits keep the document depth, the rest write 8', () => {
  for (const f of ['png', 'tiff', 'pgm', 'ppm', 'pam', 'raw', 'psd', 'psb'] as const) assert.equal(exportBits(f, 16), 16)
  for (const f of ['jpeg', 'gif', 'bmp', 'tga', 'pdf'] as const) assert.equal(exportBits(f, 16), 8)
  assert.equal(exportBits('svg', 16), 16)
  assert.equal(exportBits('pbm', 16), 1)
  assert.equal(exportBits('tga', 16, { tgaBits: 16 }), 5)
  assert.equal(exportBits('tga', 16, { tgaBits: 16, gray: true }), 8)
  assert.equal(exportBits('png', 8), 8)
})

test('the outcome names the depth, the conversion and the embedded profile before the export', () => {
  const png = exportOutcome({ format: 'png', depth: 16, profile: P3, convertSrgb: true, embedProfile: true })
  assert.deepEqual(png, { bits: 16, profile: 'sRGB IEC61966-2.1', convertedFrom: 'Display P3', narrowed: false })
  assert.equal(outcomeText(png), '16 bits per channel · Display P3 converted to sRGB · sRGB IEC61966-2.1 embedded')
  const jpeg = exportOutcome({ format: 'jpeg', depth: 16, profile: P3, convertSrgb: false, embedProfile: true })
  assert.equal(jpeg.narrowed, true)
  assert.equal(outcomeText(jpeg), '8 bits per channel (the document has 16; the format holds 8) · Display P3 embedded')
  const gif = exportOutcome({ format: 'gif', depth: 8, profile: P3, convertSrgb: false, embedProfile: true })
  assert.equal(outcomeText(gif), '8 bits per channel · no color profile embedded')
  const psd = exportOutcome({ format: 'psd', depth: 16, profile: P3, convertSrgb: true, embedProfile: true })
  assert.deepEqual(psd, { bits: 16, profile: 'Display P3', convertedFrom: null, narrowed: false })
})

test('the receipt text says what the written file holds', () => {
  const written = { bits_per_channel: 16, channels: 'RGBA', profile: 'sRGB IEC61966-2.1', converted_from: 'Display P3' }
  assert.equal(writtenText(written), '16-bit RGBA, sRGB IEC61966-2.1 converted from Display P3')
  assert.equal(writtenText({ bits_per_channel: 8, channels: 'Indexed', profile: null, converted_from: null }), '8-bit Indexed, no color profile')
  assert.equal(writtenText(undefined), '')
})
