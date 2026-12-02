import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { PageKind } from '../../model/display.ts'
import type { Rect } from '../../model/types.ts'
import type { PageAtlas } from './atlas.ts'
import { levelGeometry, MISSING } from './atlasGeometry.ts'
import { TILE } from '../../model/display.ts'
import type { PageFocus } from './pageQueue.ts'
import { type PageHost, PageStreamer } from './pageStreamer.ts'

class FakeAtlas {
  readonly geometry = levelGeometry(16 * TILE, 16 * TILE)
  readonly bpp = 4
  readonly written: string[] = []
  entry(_slot: number, level: number, tx: number, ty: number): number {
    return this.written.includes(`${level}:${tx}:${ty}`) ? 1 : MISSING
  }
  write(_slot: number, rect: Rect, _data: Uint8Array, _stride: number, _w: number, _h: number, level: number): void {
    this.written.push(`${level}:${rect.x / TILE}:${rect.y / TILE}`)
  }
}

function setup(focus: PageFocus | null, delay?: () => number) {
  const atlas = new FakeAtlas()
  const state = { frame: 1 }
  const dirty: string[] = []
  const host: PageHost = {
    atlas: () => atlas as unknown as PageAtlas,
    slot: () => 0,
    slotOf: () => 0,
    markDirty: (rect, id) => void dirty.push(`${id}:${rect.x / TILE}:${rect.y / TILE}`),
    usage: () => ({}),
    focus: () => focus,
    frame: () => state.frame,
    ...(delay ? { delay } : {}),
  }
  const streamer = new PageStreamer(host)
  const calls: string[] = []
  const pending: Array<() => void> = []
  streamer.setLoader(
    (_id: string, _kind: PageKind, level: number, rect: Rect) => {
      calls.push(`${level}:${rect.x / TILE}:${rect.y / TILE}`)
      return new Promise((resolve) => pending.push(() => resolve(new Uint8Array(rect.w * rect.h * 4))))
    },
    () => {},
  )
  const flush = async () => {
    for (let i = 0; i < 5; i++) await new Promise((r) => setTimeout(r, 0))
  }
  const release = async () => {
    while (pending.length) {
      for (const go of pending.splice(0)) go()
      await flush()
    }
  }
  return { atlas, state, streamer, calls, dirty, flush, release }
}

describe('PageStreamer queue', () => {
  test('loads the pages nearest the view centre first', async () => {
    const { streamer, calls, flush, release } = setup({ x: 8 * TILE, y: 8 * TILE, level: 0 })
    const tiles = [0, 15, 7, 3, 8, 12, 9, 1, 6, 14]
    const done = tiles.map((t) => streamer.request('a', 'pixels', 0, t, t, true))
    await flush()
    assert.deepEqual(calls, ['0:7:7', '0:8:8', '0:9:9', '0:6:6', '0:3:3', '0:12:12'])
    await release()
    await Promise.all(done)
    assert.deepEqual(calls.slice(6), ['0:1:1', '0:14:14', '0:0:0', '0:15:15'])
  })

  test('queued view pages that the last frame no longer asked for are dropped before fetching', async () => {
    const { atlas, state, streamer, calls, flush, release } = setup({ x: 0, y: 0, level: 0 })
    const done = Array.from({ length: 10 }, (_, i) => streamer.request('a', 'pixels', 0, i, 0, true))
    await flush()
    assert.equal(calls.length, 6)
    state.frame = 2
    void streamer.request('a', 'pixels', 0, 7, 0, true)
    await release()
    await Promise.all(done)
    assert.deepEqual(calls.slice(6), ['0:7:0'])
    assert.equal(streamer.stats.dropped, 3)
    assert.equal(atlas.written.length, 7)
  })

  test('parking drops queued view pages but keeps pinned and golden loads', async () => {
    const { streamer, calls, flush, release } = setup(null)
    const done = Array.from({ length: 8 }, (_, i) => streamer.request('a', 'pixels', 0, i, 0, i !== 7))
    await flush()
    streamer.park()
    await release()
    await Promise.all(done)
    assert.deepEqual(calls, ['0:0:0', '0:1:0', '0:2:0', '0:3:0', '0:4:0', '0:5:0', '0:7:0'])
    assert.equal(streamer.stats.dropped, 1)
  })

  test('a view request for a page already queued as a hold load stays a hold load', async () => {
    const { state, streamer, calls, flush, release } = setup(null)
    const done = Array.from({ length: 7 }, (_, i) => streamer.request('a', 'pixels', 0, i, 0, i !== 6))
    void streamer.request('a', 'pixels', 0, 6, 0, true)
    await flush()
    state.frame = 5
    await release()
    await Promise.all(done)
    assert.equal(calls.at(-1), '0:6:0')
    assert.equal(streamer.stats.dropped, 0)
  })

  test('the test delay holds each fetch back, and every page that lands marks its layer dirty', async () => {
    const waits = [30, 0, 10]
    const { streamer, calls, dirty, release } = setup(null, () => waits.shift() ?? 0)
    const done = [0, 1, 2].map((t) => streamer.request('a', 'pixels', 0, t, 0))
    await new Promise((r) => setTimeout(r, 5))
    assert.deepEqual(calls, ['0:1:0'])
    await new Promise((r) => setTimeout(r, 40))
    assert.deepEqual(calls, ['0:1:0', '0:2:0', '0:0:0'])
    await release()
    await Promise.all(done)
    assert.deepEqual(dirty, ['a:1:0', 'a:2:0', 'a:0:0'])
  })
})
