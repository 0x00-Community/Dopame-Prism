import { createToolPreset } from '../../actions/index.ts'
import { resetToolSettings, type ToolId } from '../../state/store.ts'
import { ANNOTATE_TOOLS } from './annotate.ts'
import { CROP_TOOLS } from './crop.ts'
import type { ToolDescriptor } from './descriptor.ts'
import { FILL_TOOLS } from './fill.ts'
import { MOVE_TOOLS } from './move.ts'
import { PAINT_TOOLS } from './paint.ts'
import { RETOUCH_TOOLS } from './retouch.ts'
import { SELECT_TOOLS } from './select.ts'
import { SHAPE_TOOLS } from './shape.ts'
import { TYPE_TOOLS } from './type.ts'
import { VIEW_TOOLS } from './view.ts'

export const TOOL_DESCRIPTORS = {
  ...MOVE_TOOLS,
  ...SELECT_TOOLS,
  ...PAINT_TOOLS,
  ...RETOUCH_TOOLS,
  ...FILL_TOOLS,
  ...CROP_TOOLS,
  ...TYPE_TOOLS,
  ...SHAPE_TOOLS,
  ...VIEW_TOOLS,
  ...ANNOTATE_TOOLS,
} as const satisfies Record<ToolId, ToolDescriptor>

export function resetTool(tool: ToolId): void {
  resetToolSettings(TOOL_DESCRIPTORS[tool].settings)
}

export function saveToolPreset(tool: ToolId, name: string, includeColor: boolean): void {
  const { settings, presetColor } = TOOL_DESCRIPTORS[tool]
  createToolPreset(name, includeColor && presetColor, settings)
}
