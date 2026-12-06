import { test } from 'node:test'
import assert from 'node:assert/strict'
import { pdfReport } from './pdf.ts'

test('a 16-bit document declares the 8-bit JPEG inside its PDF copy', () => {
  assert.equal(pdfReport(8), null)
  assert.deepEqual(pdfReport(16), { preserved: [], degraded: ['16 bits per channel saved as 8 (the PDF embeds the image as JPEG)'], lost: [] })
})
