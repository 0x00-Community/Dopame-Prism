import { test } from 'node:test'
import assert from 'node:assert/strict'
import { selAt } from './common.ts'

test('selAt samples the selection texture of the named uniform block', () => {
  assert.equal(
    selAt('P', 'selOn'),
    [
      'fn selAt(q: vec2<i32>) -> f32 {',
      '  if (P.selOn == 0u) { return 1.0; }',
      '  let o = q - P.selRect.xy;',
      '  if (any(o < vec2<i32>(0)) || any(o >= P.selRect.zw)) { return 0.0; }',
      '  return textureLoad(sel, o, 0).r;',
      '}',
    ].join('\n'),
  )
  assert.match(selAt('B'), /if \(B\.hasSel == 0u\)/)
})
