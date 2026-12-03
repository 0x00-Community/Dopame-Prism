import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { ToolId } from '../../state/store.ts'
import { TOOLS } from '../app/toolDefs.ts'
import { BRUSH_TOOLS } from '../viewport/gestures/paint.ts'
import { TOOL_DESCRIPTORS } from './index.ts'

const LEGACY_TOOLS: readonly (readonly [ToolId, string, string, string])[] = [
  ['move', 'move', 'Move Tool', 'V'],
  ['artboard', 'artboard', 'Artboard Tool', 'V'],
  ['marquee', 'marquee', 'Rectangular Marquee Tool', 'M'],
  ['ellipse', 'ellipse', 'Elliptical Marquee Tool', 'M'],
  ['rowMarquee', 'rowMarquee', 'Single Row Marquee Tool', ''],
  ['columnMarquee', 'columnMarquee', 'Single Column Marquee Tool', ''],
  ['lasso', 'lasso', 'Lasso Tool', 'L'],
  ['polygon', 'polygon', 'Polygonal Lasso Tool', 'L'],
  ['magneticLasso', 'magnet', 'Magnetic Lasso Tool', 'L'],
  ['objectSelection', 'objectSel', 'Object Selection Tool', 'W'],
  ['quickSelection', 'quickSel', 'Quick Selection Tool', 'W'],
  ['wand', 'wand', 'Magic Wand Tool', 'W'],
  ['crop', 'crop', 'Crop Tool', 'C'],
  ['perspectiveCrop', 'perspectiveCrop', 'Perspective Crop Tool', 'C'],
  ['pen', 'pen', 'Pen Tool', 'P'],
  ['freeformPen', 'freeformPen', 'Freeform Pen Tool', 'P'],
  ['curvaturePen', 'curvaturePen', 'Curvature Pen Tool', 'P'],
  ['addAnchor', 'plus', 'Add Anchor Point Tool', 'P'],
  ['deleteAnchor', 'minus', 'Delete Anchor Point Tool', 'P'],
  ['convertPoint', 'chevronUp', 'Convert Point Tool', 'P'],
  ['type', 'type', 'Horizontal Type Tool', 'T'],
  ['typeMask', 'typeMask', 'Horizontal Type Mask Tool', 'T'],
  ['verticalType', 'verticalType', 'Vertical Type Tool', 'T'],
  ['verticalTypeMask', 'verticalTypeMask', 'Vertical Type Mask Tool', 'T'],
  ['pathSelect', 'pathSelect', 'Path Selection Tool', 'A'],
  ['directSelect', 'directSelect', 'Direct Selection Tool', 'A'],
  ['rectangle', 'rectShape', 'Rectangle Tool', 'U'],
  ['roundedRect', 'roundRectShape', 'Rounded Rectangle Tool', 'U'],
  ['ellipseShape', 'ellipseShape', 'Ellipse Tool', 'U'],
  ['triangleShape', 'triangleShape', 'Triangle Tool', 'U'],
  ['polygonShape', 'polygonShape', 'Polygon Tool', 'U'],
  ['lineShape', 'lineShape', 'Line Tool', 'U'],
  ['eyedropper', 'eyedropper', 'Eyedropper Tool', 'I'],
  ['colorSampler', 'sampler', 'Color Sampler Tool', 'I'],
  ['ruler', 'ruler', 'Ruler Tool', 'I'],
  ['note', 'note', 'Note Tool', 'I'],
  ['count', 'count', 'Count Tool', 'I'],
  ['brush', 'brush', 'Brush Tool', 'B'],
  ['pencil', 'pencil', 'Pencil Tool', 'B'],
  ['colorReplace', 'colorReplace', 'Color Replacement Tool', 'B'],
  ['mixer', 'mixer', 'Mixer Brush Tool', 'B'],
  ['spotHealing', 'sparkles', 'Spot Healing Brush Tool', 'J'],
  ['remove', 'brushCleaning', 'Remove Tool', 'J'],
  ['healing', 'bandage', 'Healing Brush Tool', 'J'],
  ['patch', 'patch', 'Patch Tool', 'J'],
  ['contentAwareMove', 'contentAwareMove', 'Content-Aware Move Tool', 'J'],
  ['redEye', 'redEye', 'Red Eye Tool', 'J'],
  ['cloneStamp', 'stamp', 'Clone Stamp Tool', 'S'],
  ['patternStamp', 'patternStamp', 'Pattern Stamp Tool', 'S'],
  ['historyBrush', 'history', 'History Brush Tool', 'Y'],
  ['dodge', 'sunDim', 'Dodge Tool', 'O'],
  ['burn', 'flame', 'Burn Tool', 'O'],
  ['sponge', 'blend', 'Sponge Tool', 'O'],
  ['blur', 'droplet', 'Blur Tool', ''],
  ['sharpen', 'triangle', 'Sharpen Tool', ''],
  ['smudge', 'pointer', 'Smudge Tool', ''],
  ['eraser', 'eraser', 'Eraser Tool', 'E'],
  ['backgroundEraser', 'eraser', 'Background Eraser Tool', 'E'],
  ['magicEraser', 'wand', 'Magic Eraser Tool', 'E'],
  ['gradient', 'gradient', 'Gradient Tool', 'G'],
  ['bucket', 'bucket', 'Paint Bucket Tool', 'G'],
  ['customShape', 'shapes', 'Custom Shape Tool', 'U'],
  ['hand', 'hand', 'Hand Tool', 'H'],
  ['rotateView', 'rotateCw', 'Rotate View Tool', 'R'],
  ['zoom', 'zoom', 'Zoom Tool', 'Z'],
]

const LEGACY_CURSORS: Record<ToolId, string> = {
  move: 'move',
  artboard: 'default',
  marquee: 'crosshair',
  ellipse: 'crosshair',
  lasso: 'crosshair',
  polygon: 'crosshair',
  magneticLasso: 'crosshair',
  wand: 'crosshair',
  quickSelection: 'none',
  objectSelection: 'crosshair',
  crop: 'crosshair',
  pen: 'crosshair',
  freeformPen: 'crosshair',
  curvaturePen: 'crosshair',
  rowMarquee: 'crosshair',
  columnMarquee: 'crosshair',
  addAnchor: 'crosshair',
  deleteAnchor: 'crosshair',
  convertPoint: 'crosshair',
  pathSelect: 'default',
  directSelect: 'default',
  type: 'text',
  typeMask: 'text',
  verticalType: 'vertical-text',
  verticalTypeMask: 'vertical-text',
  rectangle: 'crosshair',
  roundedRect: 'crosshair',
  ellipseShape: 'crosshair',
  polygonShape: 'crosshair',
  triangleShape: 'crosshair',
  lineShape: 'crosshair',
  customShape: 'crosshair',
  perspectiveCrop: 'crosshair',
  eyedropper: 'crosshair',
  ruler: 'crosshair',
  note: 'default',
  count: 'crosshair',
  colorSampler: 'crosshair',
  brush: 'none',
  pencil: 'none',
  patternStamp: 'none',
  colorReplace: 'none',
  cloneStamp: 'none',
  historyBrush: 'none',
  healing: 'none',
  spotHealing: 'none',
  remove: 'none',
  patch: 'crosshair',
  contentAwareMove: 'crosshair',
  redEye: 'crosshair',
  dodge: 'none',
  burn: 'none',
  sponge: 'none',
  blur: 'none',
  sharpen: 'none',
  smudge: 'none',
  mixer: 'none',
  eraser: 'none',
  bucket: 'crosshair',
  magicEraser: 'crosshair',
  backgroundEraser: 'none',
  gradient: 'crosshair',
  hand: 'grab',
  rotateView: 'grab',
  zoom: 'zoom-in',
}

const SELECT_TOOLS = new Set<string>(['marquee', 'ellipse', 'rowMarquee', 'columnMarquee', 'lasso', 'polygon', 'magneticLasso', 'objectSelection', 'quickSelection', 'wand'])
const TONING_TOOLS = new Set<string>(['backgroundEraser', 'dodge', 'burn', 'sponge', 'blur', 'sharpen', 'smudge', 'mixer'])
const VIEW_TOOLS = new Set<string>(['hand', 'zoom', 'rotateView'])
const isBrush = (id: string) => (BRUSH_TOOLS as readonly string[]).includes(id)

describe('tool faces', () => {
  test('icon, label and shortcut letter match the former toolDefs table, in its order', () => {
    assert.deepEqual(
      TOOLS.map((t) => [t.id, t.icon, t.label, t.key]),
      LEGACY_TOOLS.map((row) => [...row]),
    )
  })

  test('each tool keeps the canvas cursor it had in the former CURSORS table', () => {
    for (const [id, tool] of Object.entries(TOOL_DESCRIPTORS)) assert.equal(tool.cursor, LEGACY_CURSORS[id as ToolId], id)
  })

  test('the right-click menu group matches the former tool sets', () => {
    for (const [id, tool] of Object.entries(TOOL_DESCRIPTORS)) {
      const legacy = VIEW_TOOLS.has(id) ? 'view' : isBrush(id) || TONING_TOOLS.has(id) ? 'brush' : SELECT_TOOLS.has(id) ? 'select' : 'plain'
      assert.equal(tool.canvasMenu, legacy, id)
    }
  })
})
