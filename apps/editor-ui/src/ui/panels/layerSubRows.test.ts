import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { filterMaskItems } from './layerSubRows.tsx'

const labels = (items: ReturnType<typeof filterMaskItems>) => items.map((i) => (i === 'separator' ? '-' : i.label))

describe('filterMaskItems', () => {
  test('offers to add a mask when there is none', () => {
    assert.deepEqual(labels(filterMaskItems('L1', undefined)), ['Add Filter Mask', 'Add Filter Mask from Selection'])
  })

  test('offers disable, link and delete for an enabled unlinked mask and the reverse when disabled and linked', () => {
    assert.deepEqual(labels(filterMaskItems('L1', { enabled: true, linked: false, default: 255, generation: 1 })), ['Disable Filter Mask', 'Link Filter Mask', 'Delete Filter Mask'])
    assert.deepEqual(labels(filterMaskItems('L1', { enabled: false, linked: true, default: 255, generation: 1 })), ['Enable Filter Mask', 'Unlink Filter Mask', 'Delete Filter Mask'])
  })
})
