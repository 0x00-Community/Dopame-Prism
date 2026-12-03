import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { layeredFormat, psdName, retryAfterFailure, saveTarget, sourceFormat, type DocSource, type SaveRequest } from './saveTarget.ts'

const psd: DocSource = { name: 'poster.psd', format: 'psd' }
const base: SaveRequest = { command: 'save', docName: 'poster', smartChild: false, source: psd, access: 'granted' }

describe('save target', () => {
  test('Save writes a PSD it can write back in place, without asking', () => {
    assert.deepEqual(saveTarget(base), { kind: 'inPlace', name: 'poster.psd' })
  })

  test('Save As always asks, suggesting the document’s file name', () => {
    assert.deepEqual(saveTarget({ ...base, command: 'saveAs' }), { kind: 'ask', suggestedName: 'poster.psd', reason: null })
  })

  test('an untitled document asks, named after the document', () => {
    assert.deepEqual(saveTarget({ ...base, source: null, docName: 'Untitled-3', access: 'readOnly' }), { kind: 'ask', suggestedName: 'Untitled-3.psd', reason: null })
    assert.deepEqual(saveTarget({ ...base, source: null, docName: 'v1.2 final' }), { kind: 'ask', suggestedName: 'v1.2 final.psd', reason: null })
  })

  test('a read-only PSD asks and says why', () => {
    const t = saveTarget({ ...base, access: 'readOnly' })
    assert.equal(t.kind, 'ask')
    assert.ok(t.kind === 'ask' && t.suggestedName === 'poster.psd' && t.reason?.includes('read-only'))
  })

  test('a PSD whose write permission was denied asks and says writing wasn’t allowed', () => {
    const t = saveTarget({ ...base, access: 'denied' })
    assert.ok(t.kind === 'ask' && t.suggestedName === 'poster.psd')
    assert.equal(t.kind === 'ask' && t.reason, 'Writing to poster.psd wasn’t allowed, so Save asks where to save instead; pick poster.psd to replace it.')
    assert.ok(t.kind === 'ask' && !t.reason?.includes('read-only'))
  })

  test('a writable PSB is saved back in place as a PSB', () => {
    const big: DocSource = { name: 'big.psb', format: 'psb' }
    assert.deepEqual(saveTarget({ ...base, source: big }), { kind: 'inPlace', name: 'big.psb' })
    assert.deepEqual(saveTarget({ ...base, source: big, command: 'saveAs' }), { kind: 'ask', suggestedName: 'big.psb', reason: null })
    const t = saveTarget({ ...base, source: big, access: 'readOnly' })
    assert.ok(t.kind === 'ask' && t.suggestedName === 'big.psb' && t.reason?.includes('read-only'))
    const failed = retryAfterFailure(big, 'ENOSPC')
    assert.ok(failed.kind === 'ask' && failed.suggestedName === 'big.psb')
  })

  test('the layered format follows the chosen file name', () => {
    assert.equal(layeredFormat('big.PSB'), 'psb')
    assert.equal(layeredFormat('poster.psd'), 'psd')
    assert.equal(layeredFormat('no extension'), 'psd')
    assert.equal(psdName('scan.tif', 'psb'), 'scan.psb')
  })

  test('a flattened format asks for a PSD named after it, even when writable', () => {
    for (const name of ['photo.png', 'shot.JPG', 'scan.tiff', 'anim.gif']) {
      const t = saveTarget({ ...base, source: { name, format: sourceFormat(name) } })
      assert.ok(t.kind === 'ask' && t.suggestedName === psdName(name) && t.reason?.includes('can’t keep layers'), name)
    }
    const png = saveTarget({ ...base, source: { name: 'photo.png', format: 'flat' } })
    assert.ok(png.kind === 'ask' && png.suggestedName === 'photo.psd' && png.reason?.includes('PNG file'))
  })

  test('a smart object’s contents go back to the parent on Save, but Save As asks', () => {
    assert.deepEqual(saveTarget({ ...base, smartChild: true, source: null }), { kind: 'smart' })
    assert.equal(saveTarget({ ...base, smartChild: true, command: 'saveAs', source: null, docName: 'Logo.psb' }).kind, 'ask')
  })

  test('a failed in-place write falls back to asking', () => {
    const t = retryAfterFailure(psd, 'EACCES')
    assert.ok(t.kind === 'ask' && t.suggestedName === 'poster.psd' && t.reason?.includes('EACCES'))
  })

  test('source formats come from the extension', () => {
    assert.equal(sourceFormat('a.PSD'), 'psd')
    assert.equal(sourceFormat('a.psb'), 'psb')
    assert.equal(sourceFormat('a.png'), 'flat')
    assert.equal(sourceFormat('psd'), 'flat')
    assert.equal(psdName('.hidden'), '.hidden.psd')
    assert.equal(psdName(' .png'), 'Untitled.psd')
  })
})
