import { setTool } from '../../../actions/index.ts'
import type { ToolId } from '../../../state/store.ts'

export const SPRING_MS = 300

export interface KeyTiming {
  readonly timeStamp?: number
  readonly repeat?: boolean
}

interface Held {
  readonly code: string
  readonly previous: ToolId
  readonly since: number
  readonly used: boolean
}

export class SpringTools {
  private held: Held | null = null
  private pending: ToolId | null = null
  private dragging = false

  constructor(
    private readonly setTool: (tool: ToolId) => void,
    private readonly now: () => number = () => performance.now(),
  ) {}

  private at(event?: KeyTiming): number {
    const stamp = event?.timeStamp
    return typeof stamp === 'number' && Number.isFinite(stamp) && stamp > 0 ? stamp : this.now()
  }

  press(code: string, current: ToolId, next: ToolId, event?: KeyTiming): void {
    if (event?.repeat) return
    if (this.held?.code === code) this.held = null
    const previous = this.held?.previous ?? this.pending ?? current
    this.pending = null
    this.held = next === previous ? null : { code, previous, since: this.at(event), used: this.dragging }
  }

  release(code: string, event?: KeyTiming): void {
    const held = this.held
    if (!held || held.code !== code) return
    this.held = null
    if (!held.used && this.at(event) - held.since < SPRING_MS) return
    if (this.dragging) this.pending = held.previous
    else this.setTool(held.previous)
  }

  gestureStart(): void {
    this.dragging = true
    if (this.held) this.held = { ...this.held, used: true }
  }

  gestureEnd(): void {
    this.dragging = false
    const back = this.pending
    this.pending = null
    if (back) this.setTool(back)
  }

  reset(): void {
    this.held = null
    this.pending = null
  }
}

export const springTools = new SpringTools(setTool)
