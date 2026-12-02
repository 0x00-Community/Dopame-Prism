import { useEffect, useRef } from 'react'
import * as actions from '../../actions/index.ts'
import type { EditOp } from '../../model/ops.ts'

export function useDebouncedPreview(deps: readonly unknown[], show: () => void, revert: () => void, delay: number): () => void {
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  const done = useRef(false)
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(show, delay)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, deps)
  useEffect(
    () => () => {
      if (!done.current) revert()
    },
    [],
  )
  return () => {
    if (timer.current) clearTimeout(timer.current)
    done.current = true
  }
}

export function useWorkerOpPreview(label: string, shown: EditOp | null, preview: boolean, after?: () => void): () => void {
  const run = (edit: EditOp | null) => {
    const pending = actions.previewWorkerOp(label, edit)
    if (after) void pending.then(after)
  }
  return useDebouncedPreview(
    [JSON.stringify(shown), preview],
    () => run(preview ? shown : null),
    () => run(null),
    250,
  )
}
