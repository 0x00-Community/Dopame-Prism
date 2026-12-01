import * as actions from '../../actions/index.ts'
import { store, type ToolId } from '../../state/store.ts'
import { loadToolMemory, saveToolMemory } from '../../platform/toolbarPrefs.ts'
import type { IconName } from '../widgets/widgets.tsx'

interface ToolDef {
  readonly id: ToolId
  readonly icon: IconName
  readonly label: string
  readonly key: string
}

const T = {
  move: { id: 'move', icon: 'move', label: 'Move Tool', key: 'V' },
  artboard: { id: 'artboard', icon: 'artboard', label: 'Artboard Tool', key: 'V' },
  marquee: { id: 'marquee', icon: 'marquee', label: 'Rectangular Marquee Tool', key: 'M' },
  ellipse: { id: 'ellipse', icon: 'ellipse', label: 'Elliptical Marquee Tool', key: 'M' },
  rowMarquee: { id: 'rowMarquee', icon: 'rowMarquee', label: 'Single Row Marquee Tool', key: '' },
  columnMarquee: { id: 'columnMarquee', icon: 'columnMarquee', label: 'Single Column Marquee Tool', key: '' },
  lasso: { id: 'lasso', icon: 'lasso', label: 'Lasso Tool', key: 'L' },
  polygon: { id: 'polygon', icon: 'polygon', label: 'Polygonal Lasso Tool', key: 'L' },
  magneticLasso: { id: 'magneticLasso', icon: 'magnet', label: 'Magnetic Lasso Tool', key: 'L' },
  objectSelection: { id: 'objectSelection', icon: 'objectSel', label: 'Object Selection Tool', key: 'W' },
  quickSelection: { id: 'quickSelection', icon: 'quickSel', label: 'Quick Selection Tool', key: 'W' },
  wand: { id: 'wand', icon: 'wand', label: 'Magic Wand Tool', key: 'W' },
  crop: { id: 'crop', icon: 'crop', label: 'Crop Tool', key: 'C' },
  perspectiveCrop: { id: 'perspectiveCrop', icon: 'perspectiveCrop', label: 'Perspective Crop Tool', key: 'C' },
  pen: { id: 'pen', icon: 'pen', label: 'Pen Tool', key: 'P' },
  freeformPen: { id: 'freeformPen', icon: 'freeformPen', label: 'Freeform Pen Tool', key: 'P' },
  curvaturePen: { id: 'curvaturePen', icon: 'curvaturePen', label: 'Curvature Pen Tool', key: 'P' },
  addAnchor: { id: 'addAnchor', icon: 'plus', label: 'Add Anchor Point Tool', key: 'P' },
  deleteAnchor: { id: 'deleteAnchor', icon: 'minus', label: 'Delete Anchor Point Tool', key: 'P' },
  convertPoint: { id: 'convertPoint', icon: 'chevronUp', label: 'Convert Point Tool', key: 'P' },
  type: { id: 'type', icon: 'type', label: 'Horizontal Type Tool', key: 'T' },
  typeMask: { id: 'typeMask', icon: 'typeMask', label: 'Horizontal Type Mask Tool', key: 'T' },
  verticalType: { id: 'verticalType', icon: 'verticalType', label: 'Vertical Type Tool', key: 'T' },
  verticalTypeMask: { id: 'verticalTypeMask', icon: 'verticalTypeMask', label: 'Vertical Type Mask Tool', key: 'T' },
  pathSelect: { id: 'pathSelect', icon: 'pathSelect', label: 'Path Selection Tool', key: 'A' },
  directSelect: { id: 'directSelect', icon: 'directSelect', label: 'Direct Selection Tool', key: 'A' },
  rectangle: { id: 'rectangle', icon: 'rectShape', label: 'Rectangle Tool', key: 'U' },
  roundedRect: { id: 'roundedRect', icon: 'roundRectShape', label: 'Rounded Rectangle Tool', key: 'U' },
  ellipseShape: { id: 'ellipseShape', icon: 'ellipseShape', label: 'Ellipse Tool', key: 'U' },
  triangleShape: { id: 'triangleShape', icon: 'triangleShape', label: 'Triangle Tool', key: 'U' },
  polygonShape: { id: 'polygonShape', icon: 'polygonShape', label: 'Polygon Tool', key: 'U' },
  lineShape: { id: 'lineShape', icon: 'lineShape', label: 'Line Tool', key: 'U' },
  eyedropper: { id: 'eyedropper', icon: 'eyedropper', label: 'Eyedropper Tool', key: 'I' },
  colorSampler: { id: 'colorSampler', icon: 'sampler', label: 'Color Sampler Tool', key: 'I' },
  ruler: { id: 'ruler', icon: 'ruler', label: 'Ruler Tool', key: 'I' },
  note: { id: 'note', icon: 'note', label: 'Note Tool', key: 'I' },
  count: { id: 'count', icon: 'count', label: 'Count Tool', key: 'I' },
  brush: { id: 'brush', icon: 'brush', label: 'Brush Tool', key: 'B' },
  pencil: { id: 'pencil', icon: 'pencil', label: 'Pencil Tool', key: 'B' },
  colorReplace: { id: 'colorReplace', icon: 'colorReplace', label: 'Color Replacement Tool', key: 'B' },
  mixer: { id: 'mixer', icon: 'mixer', label: 'Mixer Brush Tool', key: 'B' },
  spotHealing: { id: 'spotHealing', icon: 'sparkles', label: 'Spot Healing Brush Tool', key: 'J' },
  remove: { id: 'remove', icon: 'brushCleaning', label: 'Remove Tool', key: 'J' },
  healing: { id: 'healing', icon: 'bandage', label: 'Healing Brush Tool', key: 'J' },
  patch: { id: 'patch', icon: 'patch', label: 'Patch Tool', key: 'J' },
  contentAwareMove: { id: 'contentAwareMove', icon: 'contentAwareMove', label: 'Content-Aware Move Tool', key: 'J' },
  redEye: { id: 'redEye', icon: 'redEye', label: 'Red Eye Tool', key: 'J' },
  cloneStamp: { id: 'cloneStamp', icon: 'stamp', label: 'Clone Stamp Tool', key: 'S' },
  patternStamp: { id: 'patternStamp', icon: 'patternStamp', label: 'Pattern Stamp Tool', key: 'S' },
  historyBrush: { id: 'historyBrush', icon: 'history', label: 'History Brush Tool', key: 'Y' },
  dodge: { id: 'dodge', icon: 'sunDim', label: 'Dodge Tool', key: 'O' },
  burn: { id: 'burn', icon: 'flame', label: 'Burn Tool', key: 'O' },
  sponge: { id: 'sponge', icon: 'blend', label: 'Sponge Tool', key: 'O' },
  blur: { id: 'blur', icon: 'droplet', label: 'Blur Tool', key: '' },
  sharpen: { id: 'sharpen', icon: 'triangle', label: 'Sharpen Tool', key: '' },
  smudge: { id: 'smudge', icon: 'pointer', label: 'Smudge Tool', key: '' },
  eraser: { id: 'eraser', icon: 'eraser', label: 'Eraser Tool', key: 'E' },
  backgroundEraser: { id: 'backgroundEraser', icon: 'eraser', label: 'Background Eraser Tool', key: 'E' },
  magicEraser: { id: 'magicEraser', icon: 'wand', label: 'Magic Eraser Tool', key: 'E' },
  gradient: { id: 'gradient', icon: 'gradient', label: 'Gradient Tool', key: 'G' },
  bucket: { id: 'bucket', icon: 'bucket', label: 'Paint Bucket Tool', key: 'G' },
  customShape: { id: 'customShape', icon: 'shapes', label: 'Custom Shape Tool', key: 'U' },
  hand: { id: 'hand', icon: 'hand', label: 'Hand Tool', key: 'H' },
  rotateView: { id: 'rotateView', icon: 'rotateCw', label: 'Rotate View Tool', key: 'R' },
  zoom: { id: 'zoom', icon: 'zoom', label: 'Zoom Tool', key: 'Z' },
} as const satisfies Record<string, ToolDef>

export const GROUPS: ReadonlyArray<{ readonly key: string; readonly tools: readonly ToolDef[] } | 'separator'> = [
  { key: 'move', tools: [T.move, T.artboard] },
  { key: 'marquee', tools: [T.marquee, T.ellipse, T.rowMarquee, T.columnMarquee] },
  { key: 'lasso', tools: [T.lasso, T.polygon, T.magneticLasso] },
  { key: 'wand', tools: [T.objectSelection, T.quickSelection, T.wand] },
  { key: 'crop', tools: [T.crop, T.perspectiveCrop] },
  'separator',
  { key: 'eyedropper', tools: [T.eyedropper, T.colorSampler, T.ruler, T.note, T.count] },
  { key: 'heal', tools: [T.spotHealing, T.remove, T.healing, T.patch, T.contentAwareMove, T.redEye] },
  { key: 'brush', tools: [T.brush, T.pencil, T.colorReplace, T.mixer] },
  { key: 'clone', tools: [T.cloneStamp, T.patternStamp] },
  { key: 'historyBrush', tools: [T.historyBrush] },
  { key: 'eraser', tools: [T.eraser, T.backgroundEraser, T.magicEraser] },
  { key: 'fill', tools: [T.gradient, T.bucket] },
  { key: 'blur', tools: [T.blur, T.sharpen, T.smudge] },
  { key: 'dodge', tools: [T.dodge, T.burn, T.sponge] },
  'separator',
  { key: 'pen', tools: [T.pen, T.freeformPen, T.curvaturePen, T.addAnchor, T.deleteAnchor, T.convertPoint] },
  { key: 'type', tools: [T.type, T.verticalType, T.verticalTypeMask, T.typeMask] },
  { key: 'pathSel', tools: [T.pathSelect, T.directSelect] },
  { key: 'shape', tools: [T.rectangle, T.roundedRect, T.ellipseShape, T.triangleShape, T.polygonShape, T.lineShape, T.customShape] },
  'separator',
  { key: 'hand', tools: [T.hand, T.rotateView] },
  { key: 'zoom', tools: [T.zoom] },
]

export const TOOLS: readonly ToolDef[] = Object.values(T)

export function toolForKey(letter: string, cycle: boolean): ToolId | null {
  for (const group of GROUPS) {
    if (group === 'separator') continue
    const keyed = group.tools.filter((t) => t.key.toLowerCase() === letter)
    if (keyed.length === 0) continue
    const current = store.state.groupTool[group.key] ?? group.tools[0]!.id
    const index = keyed.findIndex((t) => t.id === current)
    if (!cycle || keyed.length === 1) return keyed[Math.max(0, index)]!.id
    return keyed[(index + 1) % keyed.length]!.id
  }
  return null
}

export function chooseTool(id: ToolId): void {
  const group = GROUPS.find((g) => g !== 'separator' && g.tools.some((t) => t.id === id))
  if (group && group !== 'separator') store.set((s) => ({ groupTool: { ...s.groupTool, [group.key]: id }, flyout: null }))
  actions.setTool(id)
}

export type ToolGroup = Exclude<(typeof GROUPS)[number], 'separator'>

export function arrange(extras: readonly string[]): Array<ToolGroup | 'separator'> {
  const out: Array<ToolGroup | 'separator'> = []
  for (const g of GROUPS) {
    if (g === 'separator') {
      if (out.length > 0 && out[out.length - 1] !== 'separator') out.push(g)
    } else if (!extras.includes(g.key)) out.push(g)
  }
  while (out[out.length - 1] === 'separator') out.pop()
  return out
}

export function nextInGroup(group: ToolGroup, id: ToolId): ToolId {
  const i = group.tools.findIndex((t) => t.id === id)
  return group.tools[(i + 1) % group.tools.length]!.id
}

export function restoreToolMemory(): () => void {
  const m = loadToolMemory()
  const groupTool: Record<string, ToolId> = {}
  for (const g of GROUPS) {
    if (g === 'separator') continue
    const id = g.tools.find((t) => t.id === m.groupTool?.[g.key])?.id
    if (id) groupTool[g.key] = id
  }
  const tool = TOOLS.find((t) => t.id === m.tool)?.id
  const o = m.options
  store.set((s) => ({
    groupTool,
    ...(tool ? { tool } : {}),
    ...(m.fg ? { fg: [...m.fg] } : {}),
    ...(m.bg ? { bg: [...m.bg] } : {}),
    ...(o?.size !== undefined ? { brush: { ...s.brush, size: o.size } } : {}),
    ...(o?.spot ? { spot: o.spot } : {}),
    ...(o?.remove ? { remove: o.remove } : {}),
  }))
  let last = store.state
  return store.subscribe(() => {
    const s = store.state
    const same = s.tool === last.tool && s.groupTool === last.groupTool && s.fg === last.fg && s.bg === last.bg
    if (same && s.brush.size === last.brush.size && s.spot === last.spot && s.remove === last.remove) return
    last = s
    saveToolMemory({
      tool: s.tool,
      groupTool: s.groupTool,
      fg: [s.fg[0], s.fg[1], s.fg[2]],
      bg: [s.bg[0], s.bg[1], s.bg[2]],
      options: { size: s.brush.size, spot: s.spot, remove: s.remove },
    })
  })
}
