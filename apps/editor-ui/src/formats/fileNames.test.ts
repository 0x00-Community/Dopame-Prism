import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { EXTENSION, fileSafe, safeStem, stem, stripImageExtension, uniqueNamer } from './fileNames.ts'

describe('file names', () => {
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
  })
})
