import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { autoAdjust } from '../image/adjust.ts'
import { duplicateLayer, flattenImage, mergeVisible, newLayer, stampVisible } from '../layers/layers.ts'
import { deselect, featherSelection, invertSelection, selectAll } from '../select/selection.ts'
import { applyFilter } from '../filters/filters.ts'
import { cropToSelection, resizeCanvas, resizeImage, rotateImage, trimImage } from '../image/image.ts'
import { fillWith } from '../paint/fill.ts'
import { transformActiveLayer } from '../transform/transform.ts'
import { applyLayerStyle, deleteLayer, mergeDown, newAdjustmentLayer, stampSelected } from '../layers/layers.ts'
import { assignProfile, convertProfile } from '../document/profiles.ts'

interface FakeDoc {
  readonly session: DocumentSession
  readonly commits: string[]
}

function fakeDoc(id: string): FakeDoc {
  const commits: string[] = []
  const bounds = { x: 0, y: 0, w: 8, h: 8 }
  const layers = [
    { id: `${id}-bg`, name: 'Background', kind: 'raster', visible: true, parent_id: null, bounds },
    { id: `${id}-1`, name: 'Layer 1', kind: 'raster', visible: true, parent_id: null, bounds },
  ]
  const session = {
    id,
    layers,
    activeLayer: layers[1],
    activeLayerId: layers[1]!.id,
    selectedTop: [layers[1]!.id],
    selection: { x: 0, y: 0, w: 4, h: 4 },
    snapshot: { width: 8, height: 8, revision: 1, selection: null },
    view: { zoom: 1, panX: 0, panY: 0, rotation: 0, flip: false },
    display: { setFilter: () => undefined, previewAdjustment: () => undefined },
    previewAdjustment: () => undefined,
    changed: () => undefined,
    channelTarget: null,
    maskTarget: false,
    quickMask: null,
    commit: async (label: string, ops: EditOp[]) => {
      commits.push(`${label}:${ops[0]?.op}`)
    },
  } as unknown as DocumentSession
  return { session, commits }
}

const settle = () => new Promise((resolve) => setTimeout(resolve, 0))

describe('commands with a document parameter', () => {
  test('act on the given document, not on the foreground one', async () => {
    const front = fakeDoc('front')
    const back = fakeDoc('back')
    store.set({ docs: [front.session, back.session] as AppState['docs'], activeDoc: 'front', macroRecording: null })
    newLayer(back.session)
    duplicateLayer(back.session)
    mergeVisible(back.session)
    stampVisible(back.session)
    flattenImage(back.session)
    autoAdjust('tone', back.session)
    selectAll(back.session)
    featherSelection(2, back.session)
    invertSelection(back.session)
    deselect(back.session)
    await settle()
    assert.deepEqual(front.commits, [])
    assert.deepEqual(back.commits, [
      'New Layer:layer.create',
      'Duplicate Layer:layer.duplicate',
      'Merge Visible:layer.merge',
      'Stamp Visible:layer.stamp',
      'Flatten Image:layer.merge',
      'Auto Tone:adjust.auto',
      'Select All:selection.set',
      'Feather:selection.feather',
      'Select Inverse:selection.invert',
      'Deselect:selection.clear',
    ])
  })

  test('the remaining action step commands act on the given document', async () => {
    const front = fakeDoc('front')
    const back = fakeDoc('back')
    store.set({ docs: [front.session, back.session] as AppState['docs'], activeDoc: 'front', macroRecording: null, hud: false, filterEdit: null })
    applyFilter({ kind: 'gaussian_blur', radius: 2 }, undefined, back.session)
    resizeImage(16, 16, 'bicubic', back.session)
    resizeCanvas(16, 16, [0.5, 0.5], back.session)
    rotateImage('180', back.session)
    void trimImage('transparent', { top: true, bottom: true, left: true, right: true }, back.session)
    cropToSelection(back.session)
    fillWith('black', 1, undefined, back.session)
    transformActiveLayer('Rotate 90° Clockwise', [0, 1, -1, 0, 0, 0], back.session)
    newAdjustmentLayer('levels', back.session)
    applyLayerStyle(null, 1, 0.5, null, back.session)
    void assignProfile('srgb', back.session)
    void convertProfile('srgb', back.session)
    mergeDown(back.session)
    stampSelected(back.session)
    deleteLayer(undefined, back.session)
    await settle()
    assert.deepEqual(front.commits, [])
    assert.deepEqual(back.commits, [
      'Image Size:image.resize',
      'Canvas Size:canvas.resize',
      'Rotate 180°:image.rotate',
      'Trim:canvas.trim',
      'Crop:canvas.crop',
      'Fill:fill.apply',
      'Rotate 90° Clockwise:layer.transform',
      'New Levels Layer:adjustment.create',
      'Set Layer Styles:layer.style.set',
      'Assign Profile:image.assign_profile',
      'Convert to Profile:image.convert_profile',
      'Merge Down:layer.merge_down',
      'Stamp Down:layer.merge_down',
      'Delete Layer:layer.delete',
      'Gaussian Blur:filter.apply',
    ])
    store.set({ docs: [], activeDoc: null })
  })

  test('default to the foreground document when called without one', async () => {
    const front = fakeDoc('front')
    store.set({ docs: [front.session] as AppState['docs'], activeDoc: 'front' })
    newLayer()
    selectAll()
    await settle()
    assert.deepEqual(front.commits, ['New Layer:layer.create', 'Select All:selection.set'])
    store.set({ docs: [], activeDoc: null })
  })
})
