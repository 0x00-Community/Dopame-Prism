import * as actions from '../../actions/index.ts'
import { store, type ToolId } from '../../state/store.ts'
import { loadToolMemory, saveToolMemory } from '../../platform/toolbarPrefs.ts'
import { TOOL_DESCRIPTORS } from '../tools/index.ts'
import type { ToolDescriptor } from '../tools/descriptor.ts'
import { TOOL_FACES } from '../tools/faces.ts'

type ToolDef = ToolDescriptor

const T = TOOL_DESCRIPTORS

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

export const TOOLS: readonly ToolDef[] = (Object.keys(TOOL_FACES) as ToolId[]).map((id) => T[id])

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
