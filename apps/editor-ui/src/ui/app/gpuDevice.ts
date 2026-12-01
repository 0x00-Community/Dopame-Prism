import * as actions from '../../actions/index.ts'
import { budgetBytes, MiB } from '../../render/gpu/budget.ts'
import { GpuEngine } from '../../render/gpu/device.ts'
import { DocGpu } from '../../render/gpu/engine.ts'
import { notify } from '../../state/notify.ts'
import { store } from '../../state/store.ts'

const RETRY_MS = [0, 250, 1000, 4000]

let current: GpuEngine | null = null

export function installGpu(engine: GpuEngine): void {
  current = engine
  actions.setDisplayFactory((width, height) => new DocGpu(engine, width, height))
  void engine.device.lost.then(() => {
    if (current === engine) void recoverGpu(engine)
  })
}

export function gpuBudgetFor(percent: number): number {
  const override = Number(new URLSearchParams(location.search).get('budget'))
  return budgetBytes(store.state.backend?.ram ?? 0, percent, override > 0 ? override : null)
}

export function applyGpuBudget(engine: GpuEngine | null = current): void {
  if (!engine) return
  engine.memory.total = gpuBudgetFor(store.state.prefs.gpuMemory)
  console.log(`[gpu] page budget ${Math.round(engine.memory.total / MiB)} MiB for all documents (RAM ${Math.round((store.state.backend?.ram ?? 0) / MiB)} MiB)`)
}

export function simulateDeviceLoss(): void {
  current?.device.destroy()
}

async function recoverGpu(lost: GpuEngine): Promise<void> {
  const t0 = performance.now()
  notify('status', `WebGPU device lost (${lost.lost ?? 'unknown'}); rebuilding the display`)
  let error = 'no attempt made'
  for (const wait of RETRY_MS) {
    if (wait > 0) await new Promise((resolve) => setTimeout(resolve, wait))
    const next = await GpuEngine.create().catch((e: unknown) => String(e))
    if (typeof next === 'string') {
      error = next
      continue
    }
    next.memory.total = lost.memory.total
    next.probe = lost.probe
    next.prefixCache = lost.prefixCache
    next.pageDelay = lost.pageDelay
    next.prefixVerify = lost.prefixVerify
    installGpu(next)
    const factory = actions.displayFactory()
    const failed: string[] = []
    await Promise.all(store.state.docs.map((doc) => doc.replaceDisplay(factory).catch((e: unknown) => void failed.push(`${doc.snapshot.name}: ${String(e)}`))))
    const ms = Math.round(performance.now() - t0)
    console.log(`[gpu] device recreated in ${ms} ms, ${store.state.docs.length} document(s) redisplayed${failed.length ? `, failed: ${failed.join('; ')}` : ''}`)
    store.set({ gpuAdapter: next.info.adapter })
    if (failed.length > 0) notify('refusal', `WebGPU device recreated, but ${failed.length} document(s) could not be redisplayed: ${failed.join('; ')}`)
    else notify('status', `WebGPU device lost and recreated in ${ms} ms`)
    return
  }
  console.log(`[gpu] device lost and not recreated: ${error}`)
  store.set({ gpuError: `device lost and not recreated: ${error}` })
  notify('refusal', `The WebGPU device was lost and could not be recreated (${error}). Save your work and reload the editor.`)
}
