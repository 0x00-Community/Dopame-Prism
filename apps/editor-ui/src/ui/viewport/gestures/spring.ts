import { setTool } from '../../../actions/index.ts'
import type { ToolId } from '../../../state/store.ts'

export const SPRING_MS = 300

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

  press(code: string, current: ToolId, next: ToolId): void {
    if (this.held?.code === code) return
    const previous = this.held?.previous ?? this.pending ?? current
    this.pending = null
    this.held = next === previous ? null : { code, previous, since: this.now(), used: this.dragging }
  }

  release(code: string): void {
    const held = this.held
    if (!held || held.code !== code) return
    this.held = null
    if (!held.used && this.now() - held.since < SPRING_MS) return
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
