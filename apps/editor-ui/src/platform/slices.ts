export type SliceSteps<T> = Generator<void, T, void>

export interface SliceRun {
  cancel(): void
}

export type SliceScheduler = (run: () => void) => () => void

export const SLICE_MS = 6

export function finish<T>(steps: SliceSteps<T>): T {
  for (;;) {
    const r = steps.next()
    if (r.done) return r.value
  }
}

const nextFrame: SliceScheduler = (run) => {
  const handle = requestAnimationFrame(run)
  return () => cancelAnimationFrame(handle)
}

export function runSliced<T>(
  steps: SliceSteps<T>,
  done: (value: T) => void,
  budgetMs = SLICE_MS,
  schedule: SliceScheduler = nextFrame,
  now: () => number = () => performance.now(),
): SliceRun {
  let stopped = false
  let pending: (() => void) | null = null
  const slice = () => {
    pending = null
    if (stopped) return
    const end = now() + budgetMs
    for (;;) {
      const r = steps.next()
      if (r.done) {
        stopped = true
        done(r.value)
        return
      }
      if (now() >= end) break
    }
    pending = schedule(slice)
  }
  pending = schedule(slice)
  return {
    cancel: () => {
      if (stopped) return
      stopped = true
      pending?.()
      pending = null
      void steps.return(undefined as T)
    },
  }
}
