import { screenToDoc } from '../../model/viewXf.ts'
import * as actions from '../../actions/index.ts'
import { viewport } from '../../platform/viewport.ts'
import { perf } from '../../platform/perf.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type SelectionMode } from '../../state/store.ts'

export interface Gesture {
  move(e: PointerEvent): void
  up(e: PointerEvent): void
}

export function toDoc(
  doc: DocumentSession,
  canvas: HTMLCanvasElement,
  e: { clientX: number; clientY: number },
): { x: number; y: number; cssX: number; cssY: number } {
  const box = canvas.getBoundingClientRect()
  const cssX = e.clientX - box.left
  const cssY = e.clientY - box.top
  const dpr = viewport.dpr
  const [x, y] = screenToDoc(doc.view, dpr, viewport.width * dpr, viewport.height * dpr, cssX * dpr, cssY * dpr)
  return { x, y, cssX, cssY }
}

export function modeOf(e: { shiftKey: boolean; altKey: boolean }): SelectionMode {
  if (e.shiftKey && e.altKey) return 'intersect'
  if (e.shiftKey) return 'add'
  if (e.altKey) return 'subtract'
  return store.state.select.mode
}

export function samplesOf(e: PointerEvent): PointerEvent[] {
  const coalesced = typeof e.getCoalescedEvents === 'function' ? e.getCoalescedEvents() : []
  return coalesced.length > 0 ? coalesced : [e]
}

export class InputMeter {
  #events = 0
  #samples = 0
  #since = performance.now()
  #lastSample = 0

  record(samples: readonly PointerEvent[]): void {
    this.#events++
    this.#samples += samples.length
    for (const s of samples) {
      if (this.#lastSample > 0 && s.timeStamp > this.#lastSample) perf.sample('input:gap', s.timeStamp - this.#lastSample)
      this.#lastSample = s.timeStamp
    }
  }

  flush(label: string): void {
    const seconds = (performance.now() - this.#since) / 1000
    if (this.#events > 0) {
      const gap = perf.summary('input:gap')
      console.log(
        `[input] ${JSON.stringify({ label, events: this.#events, samples: this.#samples, seconds: +seconds.toFixed(3), eventsPerSec: +(this.#events / seconds).toFixed(1), samplesPerEvent: +(this.#samples / this.#events).toFixed(2), gapP50: gap?.p50, gapMax: gap?.max })}`,
      )
    }
    this.#events = 0
    this.#samples = 0
    this.#since = performance.now()
    this.#lastSample = 0
  }
}
