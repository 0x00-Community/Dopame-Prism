import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { ToolId } from '../../../state/store.ts'
import { SPRING_MS, SpringTools } from './spring.ts'

function rig() {
  let t = 0
  const set: ToolId[] = []
  const springs = new SpringTools((tool) => set.push(tool), () => t)
  return { springs, set, at: (ms: number) => void (t = ms) }
}

describe('spring-loaded tools', () => {
  test('a short tap switches for good', () => {
    const { springs, set, at } = rig()
    springs.press('KeyB', 'move', 'brush')
    at(SPRING_MS - 1)
    springs.release('KeyB')
    assert.deepEqual(set, [])
  })

  test('holding the key for the threshold returns to the previous tool on release', () => {
    const { springs, set, at } = rig()
    springs.press('KeyB', 'move', 'brush')
    at(SPRING_MS)
    springs.release('KeyB')
    assert.deepEqual(set, ['move'])
  })

  test('a click during a short hold still makes the tool temporary', () => {
    const { springs, set, at } = rig()
    springs.press('KeyE', 'brush', 'eraser')
    springs.gestureStart()
    springs.gestureEnd()
    at(100)
    springs.release('KeyE')
    assert.deepEqual(set, ['brush'])
  })

  test('releasing the key mid-drag waits for the drag to end', () => {
    const { springs, set, at } = rig()
    springs.press('KeyE', 'brush', 'eraser')
    springs.gestureStart()
    at(500)
    springs.release('KeyE')
    assert.deepEqual(set, [])
    springs.gestureEnd()
    assert.deepEqual(set, ['brush'])
  })

  test('a second held tool key keeps the original tool to return to', () => {
    const { springs, set, at } = rig()
    springs.press('KeyB', 'move', 'brush')
    springs.press('KeyE', 'brush', 'eraser')
    at(400)
    springs.release('KeyB')
    springs.release('KeyE')
    assert.deepEqual(set, ['move'])
  })

  test('other keys and the current tool key do nothing', () => {
    const { springs, set, at } = rig()
    springs.press('KeyV', 'move', 'move')
    at(400)
    springs.release('KeyV')
    springs.release('Space')
    assert.deepEqual(set, [])
  })

  test('a lost key-up (window blur) forgets the held key', () => {
    const { springs, set, at } = rig()
    springs.press('KeyB', 'move', 'brush')
    springs.reset()
    at(400)
    springs.release('KeyB')
    springs.press('KeyE', 'brush', 'eraser')
    at(800)
    springs.release('KeyE')
    assert.deepEqual(set, ['brush'])
  })

  test('late handling uses the event time stamps: 80 ms apart is a tap', () => {
    const { springs, set, at } = rig()
    at(1000)
    springs.press('KeyB', 'hand', 'brush', { timeStamp: 600 })
    at(1450)
    springs.release('KeyB', { timeStamp: 680 })
    assert.deepEqual(set, [])
  })

  test('a quick key-down handled on time and a key-up handled late is still a tap', () => {
    const { springs, set, at } = rig()
    at(600)
    springs.press('KeyB', 'hand', 'brush', { timeStamp: 600 })
    at(1200)
    springs.release('KeyB', { timeStamp: 690 })
    assert.deepEqual(set, [])
  })

  test('a hold measured by time stamps returns even when handled quickly', () => {
    const { springs, set, at } = rig()
    at(1000)
    springs.press('KeyB', 'hand', 'brush', { timeStamp: 100 })
    at(1010)
    springs.release('KeyB', { timeStamp: 100 + SPRING_MS })
    assert.deepEqual(set, ['hand'])
  })

  test('key repeat does not restart the hold', () => {
    const { springs, set, at } = rig()
    springs.press('KeyE', 'brush', 'eraser', { timeStamp: 10 })
    springs.press('KeyE', 'eraser', 'eraser', { timeStamp: 250, repeat: true })
    springs.press('KeyE', 'eraser', 'eraser', { timeStamp: 280, repeat: true })
    at(5000)
    springs.release('KeyE', { timeStamp: 400 })
    assert.deepEqual(set, ['brush'])
  })

  test('a second key-down without a key-up in between drops the lost hold', () => {
    const { springs, set } = rig()
    springs.press('KeyB', 'hand', 'brush', { timeStamp: 10 })
    springs.press('KeyB', 'brush', 'brush', { timeStamp: 900 })
    springs.release('KeyB', { timeStamp: 950 })
    assert.deepEqual(set, [])
  })

  test('missing or zero time stamps fall back to the handling clock', () => {
    const { springs, set, at } = rig()
    at(100)
    springs.press('KeyB', 'move', 'brush', { timeStamp: 0 })
    at(100 + SPRING_MS)
    springs.release('KeyB', {})
    assert.deepEqual(set, ['move'])
  })
})
