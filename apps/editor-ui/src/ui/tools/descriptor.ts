import type { ComponentType } from 'react'
import type { ToolId, ToolKey } from '../../state/store.ts'
import type { ToolOptionsProps } from '../options/tools/common.tsx'
import type { Gesture } from '../viewport/input.ts'
import type { GestureContext } from '../viewport/gestures/context.ts'
import { TOOL_FACES, type ToolFace } from './faces.ts'

export type ToolGesture = (ctx: GestureContext) => Gesture | null

export type ToolPriority = 'beforeSelectMask' | 'beforeModal' | 'normal'

export interface ToolDescriptor extends ToolFace {
  readonly id: ToolId
  readonly gesture: ToolGesture
  readonly Options: ComponentType<ToolOptionsProps>
  readonly settings: readonly ToolKey[]
  readonly presetColor: boolean
  readonly priority: ToolPriority
}

export type ToolGroup<K extends ToolId> = { readonly [I in K]: ToolDescriptor & { readonly id: I } }

export function tools<K extends ToolId>(
  ids: readonly K[],
  gesture: ToolGesture,
  Options: ComponentType<ToolOptionsProps>,
  settings: readonly ToolKey[],
  presetColor = false,
  priority: ToolPriority = 'normal',
): ToolGroup<K> {
  return Object.fromEntries(ids.map((id) => [id, { id, ...TOOL_FACES[id], gesture, Options, settings, presetColor, priority }])) as unknown as ToolGroup<K>
}
