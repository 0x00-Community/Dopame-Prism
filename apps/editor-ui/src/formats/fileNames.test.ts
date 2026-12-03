import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { EXTENSION, fileSafe, formatLabel, formatOfName, netpbmFormat, safeStem, stem, stripImageExtension, uniqueNamer, untitledCount } from './fileNames.ts'

describe('file names', () => {
  test('untitledCount advances past every Untitled-N name a new document takes, so the next one is numbered after it', () => {
    assert.equal(untitledCount(0, 'Untitled-1'), 1)
    assert.equal(untitledCount(1, 'Untitled-2'), 2)
    assert.equal(untitledCount(2, 'Untitled-7'), 7)
    assert.equal(untitledCount(7, 'Untitled-3'), 7)
    assert.equal(untitledCount(2, 'Poster'), 2)
    assert.equal(untitledCount(2, 'Untitled-2 copy'), 2)
  })

  test('formatOfName reads the format from the extension, so the compatibility report can name it', () => {
    assert.equal(formatOfName('copy.ppm'), 'ppm')
    assert.equal(formatOfName('shot.JPG'), 'jpeg')
    assert.equal(formatOfName('scan.tif'), 'tiff')
    assert.equal(formatOfName('big.psb'), 'psb')
    assert.equal(formatOfName('dump.RAW'), 'raw')
    assert.equal(formatOfName('notes.txt'), null)
    assert.equal(formatOfName('odd.constructor'), null)
    assert.equal(formatOfName('noext'), null)
    assert.equal(formatOfName('.png'), null)
  })

  test('formatLabel names every saved format and falls back to File', () => {
    for (const format of Object.keys(EXTENSION).filter((f) => f !== 'svg' && f !== 'pdf')) assert.notEqual(formatLabel(formatOfName(`a.${format}`)), 'File')
    assert.equal(formatLabel('ppm'), 'Portable Pixel Map')
    assert.equal(formatLabel('raw'), 'Photoshop Raw')
    assert.equal(formatLabel('psd'), 'PSD')
    assert.equal(formatLabel(null), 'File')
  })

  test('stem drops only the last extension and keeps dot files', () => {
    assert.equal(stem('photo.final.png'), 'photo.final')
    assert.equal(stem('.hidden'), '.hidden')
    assert.equal(stem('noext'), 'noext')
  })

  test('stripImageExtension removes image extensions in any case and nothing else', () => {
    assert.equal(stripImageExtension('shot.JPEG'), 'shot')
    assert.equal(stripImageExtension('scan.tif'), 'scan')
    assert.equal(stripImageExtension('big.psb'), 'big')
    assert.equal(stripImageExtension('sprite.TGA'), 'sprite')
    assert.equal(stripImageExtension('scan.PGM'), 'scan')
    assert.equal(stripImageExtension('any.pnm'), 'any')
    assert.equal(stripImageExtension('alpha.pam'), 'alpha')
    assert.equal(stripImageExtension('dump.RAW'), 'dump')
    assert.equal(stripImageExtension('map.pdm'), 'map.pdm')
    assert.equal(stripImageExtension('notes.txt'), 'notes.txt')
    assert.equal(stripImageExtension('png'), 'png')
  })

  test('fileSafe replaces runs of unsafe characters and falls back when empty', () => {
    assert.equal(fileSafe('a/b:c*?d', 'x'), 'a_b_c_d')
    assert.equal(fileSafe('tab\there', 'x'), 'tab_here')
    assert.equal(fileSafe('   ', 'fallback'), 'fallback')
    assert.equal(safeStem('re:port.psd'), 're_port')
    assert.equal(safeStem('///.png'), '_')
    assert.equal(safeStem('', 'Layer'), 'Layer')
  })

  test('uniqueNamer numbers repeats case-insensitively', () => {
    const name = uniqueNamer()
    assert.deepEqual(['Layer', 'layer', 'Other', 'LAYER'].map(name), ['Layer', 'layer-2', 'Other', 'LAYER-3'])
  })

  test('export extensions', () => {
    assert.equal(EXTENSION.jpeg, 'jpg')
    assert.equal(EXTENSION.tiff, 'tif')
    assert.equal(EXTENSION.psb, 'psb')
    assert.equal(EXTENSION.pam, 'pam')
    assert.equal(EXTENSION.raw, 'raw')
  })

  test('netpbmFormat follows the document mode unless Portable Any Map is chosen', () => {
    assert.equal(netpbmFormat('bitmap', false), 'pbm')
    assert.equal(netpbmFormat('gray', false), 'pgm')
    assert.equal(netpbmFormat('rgb', false), 'ppm')
    assert.equal(netpbmFormat('indexed', false), 'ppm')
    assert.equal(netpbmFormat(undefined, false), 'ppm')
    assert.equal(netpbmFormat('bitmap', true), 'pam')
  })
})
