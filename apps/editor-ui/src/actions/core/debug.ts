import { perf } from '../../platform/perf.ts'
import { store } from '../../state/store.ts'
import { guarded } from './internal.ts'
import { viewport } from '../../platform/viewport.ts'

export function benchmarkReload(runs = 10, trace = false): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    if (trace) perf.enableLog(true)
    const results: number[] = []
    let bytes = 0
    for (let i = 0; i < runs; i++) {
      const r = await doc.reloadLayers()
      results.push(r.ms)
      bytes = r.bytes
    }
    if (trace) perf.enableLog(false)
    viewport.invalidate()
    const sorted = [...results].sort((a, b) => a - b)
    const p50 = sorted[Math.floor(sorted.length / 2)]!
    const line = { runs, bytes, msP50: +p50.toFixed(1), msMin: +sorted[0]!.toFixed(1), msMax: +sorted[sorted.length - 1]!.toFixed(1), MBps: +(bytes / 1e6 / (p50 / 1000)).toFixed(0) }
    console.log(`[bench] reload ${JSON.stringify(line)}`)
    store.set({ status: `Reload ×${runs}: p50 ${line.msP50} ms for ${(bytes / 2 ** 20).toFixed(0)} MiB (${line.MBps} MB/s)` })
  }) as Promise<void>
}
