import assert from 'node:assert/strict'
import { afterEach, describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { setViewport, viewportPort } from '../../platform/viewport.ts'
import { store, type AppState, type ToolId } from '../../state/store.ts'
import type { GestureContext } from '../viewport/gestures/context.ts'
import type { InputMeter } from '../viewport/input.ts'
import { TOOL_DESCRIPTORS } from './index.ts'

function fakeDoc(over: Record<string, unknown> = {}): DocumentSession {
  const layer = { id: 'L1', name: 'Layer 1', kind: 'pixel', visible: true, parent_id: null }
  return {
    id: 'tools-doc',
    activeLayer: layer,
    activeLayerId: 'L1',
    layers: [layer],
    selection: null,
    channelTarget: null,
    maskTarget: null,
    view: { zoom: 1, panX: 0, panY: 0, rotation: 0, flip: false },
    changed: () => undefined,
    ...over,
  } as unknown as DocumentSession
}

const saved = (({ docs, activeDoc, status, notice, cloneSource, guideSelected, zoomOut }: AppState) => ({ docs, activeDoc, status, notice, cloneSource, guideSelected, zoomOut }))(store.state)

function open(d: DocumentSession): void {
  store.set({ docs: [d] as AppState['docs'], activeDoc: d.id, status: '', notice: null, cloneSource: null, guideSelected: null, zoomOut: false })
}

function ctx(d: DocumentSession, active: ToolId, mods: { altKey?: boolean } = {}): GestureContext {
  const e = { altKey: false, shiftKey: false, metaKey: false, ctrlKey: false, button: 0, buttons: 1, pointerType: 'mouse', ...mods } as unknown as PointerEvent
  return {
    e,
    d,
    canvas: {} as HTMLCanvasElement,
    spaceDown: { current: false },
    guide: { current: null },
    lastDown: { current: { x: 0, y: 0, t: 0 } },
    meter: { current: {} as InputMeter },
    active,
    start: { x: 10.4, y: 20.6, cssX: 100, cssY: 50 },
  }
}

describe('tool descriptor gestures', () => {
  afterEach(() => store.set(saved))

  test('Option-click with the clone stamp sets the source and starts no stroke', () => {
    const d = fakeDoc()
    open(d)
    assert.equal(TOOL_DESCRIPTORS.cloneStamp.gesture(ctx(d, 'cloneStamp', { altKey: true })), null)
    assert.deepEqual(store.state.cloneSource, { x: 10, y: 21 })
    assert.equal(store.state.status, 'Clone source set.')
  })

  test('the clone stamp and healing brush refuse without a source point', () => {
    for (const tool of ['cloneStamp', 'healing'] as const) {
      const d = fakeDoc()
      open(d)
      assert.equal(TOOL_DESCRIPTORS[tool].gesture(ctx(d, tool)), null)
      assert.equal(store.state.notice?.kind, 'refusal')
      assert.match(store.state.notice?.text ?? '', /Option-click to define a source point/)
    }
  })

  test('toning tools and the mixer brush refuse to paint a mask', () => {
    for (const tool of ['dodge', 'burn', 'sponge', 'blur', 'sharpen', 'smudge', 'mixer'] as const) {
      const d = fakeDoc({ maskTarget: 'L1' })
      open(d)
      assert.equal(TOOL_DESCRIPTORS[tool].gesture(ctx(d, tool)), null)
      assert.equal(store.state.notice?.text, 'This tool paints layer pixels only.', tool)
    }
  })

  test('a Zoom click doubles the zoom about the click and Option-click halves it', () => {
    const port = viewportPort()
    let redraws = 0
    setViewport({ width: 200, height: 100, dpr: 1, invalidate: () => redraws++ })
    try {
      const d = fakeDoc()
      open(d)
      assert.equal(TOOL_DESCRIPTORS.zoom.gesture(ctx(d, 'zoom')), null)
      assert.equal(d.view.zoom, 2)
      assert.equal(TOOL_DESCRIPTORS.zoom.gesture(ctx(d, 'zoom', { altKey: true })), null)
      assert.equal(d.view.zoom, 1)
      assert.equal(redraws, 2)
      store.set({ zoomOut: true })
      TOOL_DESCRIPTORS.zoom.gesture(ctx(d, 'zoom'))
      assert.equal(d.view.zoom, 0.5)
    } finally {
      setViewport(port)
    }
  })
})
