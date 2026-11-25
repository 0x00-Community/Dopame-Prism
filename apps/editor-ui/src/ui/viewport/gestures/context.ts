import type { RefObject } from 'react'
import type { DocumentSession } from '../../../session/session.ts'
import type { ToolId } from '../../../state/store.ts'
import type { InputMeter } from '../input.ts'

export interface GestureInput {
  readonly e: PointerEvent
  readonly d: DocumentSession
  readonly canvas: HTMLCanvasElement
  readonly spaceDown: RefObject<boolean>
  readonly guide: RefObject<{ x0: number; y0: number; x1: number; y1: number } | null>
  readonly lastDown: RefObject<{ x: number; y: number; t: number }>
  readonly meter: RefObject<InputMeter>
}

export interface GestureContext extends GestureInput {
  readonly active: ToolId
  readonly start: { x: number; y: number; cssX: number; cssY: number }
}
