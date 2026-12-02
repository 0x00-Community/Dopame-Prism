import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { ToolId, ToolKey } from '../../state/store.ts'
import { TOOL_DESCRIPTORS } from './index.ts'

const SETTINGS: Record<ToolId, readonly ToolKey[]> = {
  move: ['moveOptions'],
  artboard: ['brush'],
  marquee: ['select'],
  ellipse: ['select'],
  rowMarquee: ['select'],
  columnMarquee: ['select'],
  lasso: ['select'],
  polygon: ['select'],
  magneticLasso: ['select'],
  objectSelection: ['wand', 'select', 'objectSel'],
  quickSelection: ['wand', 'select'],
  wand: ['wand', 'select'],
  crop: ['cropRatio', 'cropDelete'],
  perspectiveCrop: ['brush'],
  pen: ['brush'],
  freeformPen: ['brush'],
  curvaturePen: ['brush'],
  addAnchor: ['brush'],
  deleteAnchor: ['brush'],
  convertPoint: ['brush'],
  type: ['brush'],
  typeMask: ['brush'],
  verticalType: ['brush'],
  verticalTypeMask: ['brush'],
  pathSelect: ['brush'],
  directSelect: ['brush'],
  rectangle: ['brush'],
  roundedRect: ['brush'],
  ellipseShape: ['select'],
  triangleShape: ['brush'],
  polygonShape: ['select'],
  lineShape: ['brush'],
  customShape: ['brush'],
  eyedropper: ['eyedropper'],
  note: ['brush'],
  count: ['brush'],
  colorSampler: ['eyedropper'],
  ruler: ['brush'],
  brush: ['brush'],
  pencil: ['brush', 'pencilAutoErase'],
  colorReplace: ['brush'],
  mixer: ['brush', 'mixer'],
  spotHealing: ['brush', 'spot'],
  remove: ['brush', 'remove'],
  healing: ['brush'],
  patch: ['brush'],
  contentAwareMove: ['brush'],
  redEye: ['brush'],
  cloneStamp: ['brush'],
  patternStamp: ['brush'],
  historyBrush: ['brush'],
  dodge: ['tone'],
  burn: ['tone'],
  sponge: ['tone'],
  blur: ['focus'],
  sharpen: ['focus'],
  smudge: ['focus'],
  eraser: ['eraser', 'eraserMode', 'eraseToHistory'],
  backgroundEraser: ['eraser'],
  magicEraser: ['brush'],
  bucket: ['bucket'],
  gradient: ['gradient'],
  hand: ['brush'],
  rotateView: ['brush'],
  zoom: ['zoomOut'],
}

const PRESET_COLOR = new Set<ToolId>(['brush', 'pencil', 'colorReplace', 'bucket', 'gradient', 'rectangle', 'roundedRect', 'ellipseShape', 'triangleShape', 'polygonShape', 'lineShape', 'customShape', 'type', 'verticalType'])

describe('tool descriptors', () => {
  const entries = Object.entries(TOOL_DESCRIPTORS)

  test('each descriptor is filed under its own id', () => {
    assert.ok(entries.length > 0)
    for (const [key, tool] of entries) assert.equal(tool.id, key)
  })

  test('settings keys are the ones Reset Tool and tool presets used before descriptors', () => {
    for (const [key, tool] of entries) assert.deepEqual(tool.settings, SETTINGS[key as ToolId], key)
  })

  test('only painting tools offer Include Color in a new tool preset', () => {
    for (const [key, tool] of entries) assert.equal(tool.presetColor, PRESET_COLOR.has(key as ToolId), key)
  })
})
