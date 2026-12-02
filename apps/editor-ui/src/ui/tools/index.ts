import { createToolPreset } from '../../actions/index.ts'
import { resetToolSettings, toolSettingKeys, type ToolId, type ToolKey } from '../../state/store.ts'
import type { ToolDescriptor } from './descriptor.ts'
import { ANNOTATE_TOOLS } from './annotate.ts'
import { VIEW_TOOLS } from './view.ts'
import { SHAPE_TOOLS } from './shape.ts'
import { TYPE_TOOLS } from './type.ts'
import { CROP_TOOLS } from './crop.ts'
import { FILL_TOOLS } from './fill.ts'
import { RETOUCH_TOOLS } from './retouch.ts'
import { MOVE_TOOLS } from './move.ts'
import { PAINT_TOOLS } from './paint.ts'
import { SELECT_TOOLS } from './select.ts'

export const TOOL_DESCRIPTORS: Partial<Record<ToolId, ToolDescriptor>> = {
  ...MOVE_TOOLS,
  ...SELECT_TOOLS,
  ...PAINT_TOOLS,
  ...ANNOTATE_TOOLS,
  ...VIEW_TOOLS,
  ...SHAPE_TOOLS,
  ...TYPE_TOOLS,
  ...CROP_TOOLS,
  ...FILL_TOOLS,
  ...RETOUCH_TOOLS,
}

const LEGACY_PRESET_COLOR = new Set<ToolId>(['brush', 'pencil', 'colorReplace', 'bucket', 'gradient', 'rectangle', 'roundedRect', 'ellipseShape', 'triangleShape', 'polygonShape', 'lineShape', 'customShape', 'type', 'verticalType'])

function settingsOf(tool: ToolId): readonly ToolKey[] {
  return TOOL_DESCRIPTORS[tool]?.settings ?? toolSettingKeys(tool)
}

export function presetColor(tool: ToolId): boolean {
  return TOOL_DESCRIPTORS[tool]?.presetColor ?? LEGACY_PRESET_COLOR.has(tool)
}

export function resetTool(tool: ToolId): void {
  resetToolSettings(settingsOf(tool))
}

export function saveToolPreset(tool: ToolId, name: string, includeColor: boolean): void {
  createToolPreset(name, includeColor && presetColor(tool), settingsOf(tool))
}
