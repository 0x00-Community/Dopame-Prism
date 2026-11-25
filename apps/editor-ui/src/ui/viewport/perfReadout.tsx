import { useEffect, useState } from 'react'
import { perf } from '../../platform/perf.ts'
import { useApp } from '../../state/store.ts'

export function PerfReadout() {
  const hud = useApp((s) => s.hud)
  const [, tick] = useState(0)
  useEffect(() => {
    if (!hud) return
    const t = setInterval(() => tick((n) => n + 1), 500)
    return () => clearInterval(t)
  }, [hud])
  const status = useApp((s) => s.status)
  if (!hud) return <span className="muted">{status}</span>
  const fmt = (name: string) => {
    const s = perf.summary(name)
    return s ? `${s.p50.toFixed(1)}/${s.p95.toFixed(1)}` : '–'
  }
  return (
    <span className="mono muted">
      frame {fmt('frame:cpu')} · stroke→sync {fmt('sync:receipt')} · commit {fmt('edit:Brush Tool')} · input gap {fmt('input:gap')} ms · golden Δ{' '}
      {perf.summary('golden:maxdiff')?.max ?? '–'}
    </span>
  )
}
