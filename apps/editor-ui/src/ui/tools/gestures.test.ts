import assert from 'node:assert/strict'
import { afterEach, describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { setViewport, viewportPort } from '../../platform/viewport.ts'
import { store, type AppState, type ToolId } from '../../state/store.ts'
import type { GestureContext } from '../viewport/gestures/context.ts'
import { begin } from '../viewport/gestures/index.ts'
import type { Gesture, InputMeter } from '../viewport/input.ts'
import type { ToolGesture } from './descriptor.ts'
import { TOOL_DESCRIPTORS } from './index.ts'
import { switchDocument } from '../../actions/index.ts'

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

const saved = (({ docs, activeDoc, status, notice, cloneSource, guideSelected, zoomOut, docUi }: AppState) => ({ docs, activeDoc, status, notice, cloneSource, guideSelected, zoomOut, docUi }))(store.state)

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

  test('a clone source set on one document is not used on another one', () => {
    const a = fakeDoc()
    const b = fakeDoc({ id: 'tools-doc-b' })
    open(a)
    store.set({ docs: [a, b] as AppState['docs'], docUi: {} })
    TOOL_DESCRIPTORS.cloneStamp.gesture(ctx(a, 'cloneStamp', { altKey: true }))
    switchDocument(b.id)
    assert.equal(store.state.cloneSource, null)
    assert.equal(store.state.status, '')
    assert.equal(TOOL_DESCRIPTORS.cloneStamp.gesture(ctx(b, 'cloneStamp')), null)
    assert.match(store.state.notice?.text ?? '', /Option-click to define a source point/)
    switchDocument(a.id)
    assert.deepEqual(store.state.cloneSource, { x: 10, y: 21 })
    switchDocument(b.id)
    store.set({ docUi: {} })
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

describe('gesture precedence', () => {
  const table = TOOL_DESCRIPTORS as unknown as Record<ToolId, { gesture: ToolGesture }>
  const real = Object.fromEntries(Object.entries(table).map(([id, t]) => [id, t.gesture])) as Record<ToolId, ToolGesture>
  const marks = new Map<Gesture, ToolId>()
  const kept = (({ tool, selectMask, transform, crop, adjustPick, dialog }: AppState) => ({ tool, selectMask, transform, crop, adjustPick, dialog }))(store.state)
  const selectMask = { tool: 'brush', mode: 'add', size: 10, strokes: [], live: null, pending: null } as const
  const transform = { layerId: 'L1', bounds: { x: 0, y: 0, w: 100, h: 100 }, sx: 1, sy: 1, angle: 0, tx: 0, ty: 0 }

  function stub(): void {
    for (const id of Object.keys(table) as ToolId[]) {
      const mark: Gesture = { move: () => undefined, up: () => undefined }
      marks.set(mark, id)
      table[id].gesture = () => mark
    }
  }

  function press(tool: ToolId, state: Partial<AppState>, input: { space?: boolean; button?: number } = {}): string {
    const d = fakeDoc()
    open(d)
    store.set({ tool, selectMask: null, transform: null, crop: null, adjustPick: null, dialog: null, ...state })
    const e = { altKey: false, shiftKey: false, metaKey: false, ctrlKey: false, button: input.button ?? 0, buttons: 1, pointerType: 'mouse', clientX: 50, clientY: 50 }
    const canvas = { getBoundingClientRect: () => ({ left: 0, top: 0, width: 200, height: 100 }) }
    const g = begin({
      e: e as unknown as PointerEvent,
      d,
      canvas: canvas as unknown as HTMLCanvasElement,
      spaceDown: { current: input.space ?? false },
      guide: { current: null },
      lastDown: { current: { x: 0, y: 0, t: 0 } },
      meter: { current: {} as InputMeter },
    })
    if (g && marks.has(g)) return marks.get(g)!
    if (store.state.selectMask?.live) return 'selectMask'
    return g ? 'modal' : 'none'
  }

  afterEach(() => {
    for (const id of Object.keys(table) as ToolId[]) table[id].gesture = real[id]
    marks.clear()
    store.set({ ...saved, ...kept })
  })

  test('only Hand and Rotate View come before the other rules', () => {
    const early = Object.values(TOOL_DESCRIPTORS).filter((t) => t.priority !== 'normal')
    assert.deepEqual(
      early.map((t) => [t.id, t.priority]),
      [
        ['hand', 'beforeSelectMask'],
        ['rotateView', 'beforeModal'],
      ],
    )
  })

  test('Hand, Space and the middle button pan ahead of Select and Mask and of modal edits', () => {
    const port = viewportPort()
    setViewport({ width: 200, height: 100, dpr: 1, invalidate: () => undefined })
    try {
      stub()
      for (const state of [{ selectMask }, { transform }] as Partial<AppState>[]) {
        assert.equal(press('hand', state), 'hand')
        assert.equal(press('brush', state, { space: true }), 'hand')
        assert.equal(press('brush', state, { button: 1 }), 'hand')
        assert.equal(press('rotateView', state, { button: 1 }), 'hand')
      }
      assert.equal(press('brush', { selectMask }), 'selectMask')
      assert.equal(press('brush', { transform }), 'modal')
    } finally {
      setViewport(port)
    }
  })

  test('Rotate View comes after Select and Mask and ahead of modal edits', () => {
    const port = viewportPort()
    setViewport({ width: 200, height: 100, dpr: 1, invalidate: () => undefined })
    try {
      stub()
      assert.equal(press('rotateView', { transform }), 'rotateView')
      assert.equal(press('rotateView', { crop: { x: 0, y: 0, w: 50, h: 50 } }), 'rotateView')
      assert.equal(press('rotateView', { selectMask }), 'selectMask')
      assert.equal(press('zoom', { selectMask }), 'zoom')
      assert.equal(press('zoom', { transform }), 'modal')
      assert.equal(press('crop', { crop: { x: 0, y: 0, w: 50, h: 50 } }), 'crop')
    } finally {
      setViewport(port)
    }
  })

  test('the eyedropper pick for an adjustment comes before Space', () => {
    const port = viewportPort()
    setViewport({ width: 200, height: 100, dpr: 1, invalidate: () => undefined })
    try {
      stub()
      assert.notEqual(press('brush', { adjustPick: 'gray' }, { space: true }), 'hand')
    } finally {
      setViewport(port)
    }
  })
})
