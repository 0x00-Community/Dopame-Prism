import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { workerCandidates } from './locate.ts'

describe('workerCandidates', () => {
  test('lists the package layouts in the order they are tried', () => {
    const here = '/out/backend'
    assert.deepEqual(workerCandidates(here, '/repo', 'darwin-arm64', 'editor-worker'), [
      '/out/web/bin/darwin-arm64/editor-worker',
      '/web/bin/darwin-arm64/editor-worker',
      '/out/backend/bin/darwin-arm64/editor-worker',
      '/repo/public/bin/darwin-arm64/editor-worker',
      '/public/bin/darwin-arm64/editor-worker',
    ])
  })
})
