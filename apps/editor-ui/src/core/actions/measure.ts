import { store } from '../store.ts'
import { guarded } from './internal.ts'

export interface MeasureScale {
  readonly pixels: number
  readonly length: number
  readonly units: string
}

export interface Measurement {
  readonly label: string
  readonly time: string
  readonly document: string
  readonly source: 'Ruler Tool' | 'Selection' | 'Count Tool'
  readonly scale: string
  readonly count?: number
  readonly area?: number
  readonly perimeter?: number
  readonly length?: number
  readonly angle?: number
  readonly width?: number
  readonly height?: number
  readonly gray?: number
}

export const DEFAULT_SCALE: MeasureScale = { pixels: 1, length: 1, units: 'pixels' }

const round = (v: number, d = 2) => Math.round(v * 10 ** d) / 10 ** d

function scaleOf(): MeasureScale {
  return store.state.measureScale
}

function scaleLabel(s: MeasureScale): string {
  return `${s.pixels} pixels = ${s.length} ${s.units}`
}

function luma(px: Uint8Array, i: number): number {
  return 0.299 * px[i * 4]! + 0.587 * px[i * 4 + 1]! + 0.114 * px[i * 4 + 2]!
}

async function selectionRow(base: Omit<Measurement, 'source'>, k: number): Promise<Measurement | null> {
  const doc = store.doc
  const m = doc?.mask
  if (!doc || !m) return null
  const { rect, bytes } = m
  let area = 0
  let edges = 0
  const inside = (x: number, y: number) => x >= 0 && y >= 0 && x < rect.w && y < rect.h && bytes[y * rect.w + x]! >= 128
  for (let y = 0; y < rect.h; y++) {
    for (let x = 0; x < rect.w; x++) {
      if (!inside(x, y)) continue
      area++
      edges += (inside(x - 1, y) ? 0 : 1) + (inside(x + 1, y) ? 0 : 1) + (inside(x, y - 1) ? 0 : 1) + (inside(x, y + 1) ? 0 : 1)
    }
  }
  if (!area) return null
  const px = await doc.readComposite(rect, 0)
  let sum = 0
  for (let i = 0; i < bytes.length; i++) if (bytes[i]! >= 128) sum += luma(px, i)
  return {
    ...base,
    source: 'Selection',
    count: 1,
    area: round(area * k * k),
    perimeter: round(edges * k),
    width: round(rect.w * k),
    height: round(rect.h * k),
    gray: round(sum / area),
  }
}

export function recordMeasurements(): void {
  const doc = store.doc
  if (!doc) return
  const s = scaleOf()
  const k = s.length / s.pixels
  const n = store.state.measurements.length + 1
  const base = { label: `Measurement ${n}`, time: new Date().toLocaleString(), document: doc.snapshot.name, scale: scaleLabel(s) }
  const ruler = store.state.tool === 'ruler' ? store.state.ruler : null
  const push = (row: Measurement) =>
    store.set((st) => ({ measurements: [...st.measurements, row], panels: { ...st.panels, history: false, navigator: false, info: false, histogram: false, type: false, brush: false, comps: false, notes: false, measure: true } }))
  if (ruler) {
    const dx = ruler.x1 - ruler.x0
    const dy = ruler.y1 - ruler.y0
    push({ ...base, source: 'Ruler Tool', length: round(Math.hypot(dx, dy) * k), angle: round((Math.atan2(-dy, dx) * 180) / Math.PI, 1) })
    return
  }
  if (store.state.tool === 'count') {
    const group = doc.snapshot.annotations?.counts?.[store.state.countGroup]
    push({ ...base, source: 'Count Tool', count: group?.points.length ?? 0 })
    return
  }
  if (doc.selection && doc.mask) {
    void guarded(async () => {
      const row = await selectionRow(base, k)
      if (row) push(row)
    })
    return
  }
  store.set({ status: 'Make a selection, draw a line with the Ruler tool, or count with the Count tool to record a measurement.' })
}

export function deleteMeasurements(indices: readonly number[]): void {
  store.set((st) => ({ measurements: st.measurements.filter((_, i) => !indices.includes(i)) }))
}

const COLUMNS: readonly (keyof Measurement)[] = ['label', 'time', 'document', 'source', 'scale', 'count', 'area', 'perimeter', 'length', 'angle', 'width', 'height', 'gray']

export function measurementColumns(): readonly (keyof Measurement)[] {
  return COLUMNS
}

export function exportMeasurements(): void {
  const rows = store.state.measurements
  if (!rows.length) return
  const esc = (v: unknown) => {
    const t = v === undefined ? '' : String(v)
    return /[",\n]/.test(t) ? `"${t.replace(/"/g, '""')}"` : t
  }
  const text = [COLUMNS.join(','), ...rows.map((r) => COLUMNS.map((c) => esc(r[c])).join(','))].join('\n')
  void guarded(async () => {
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: 'Measurement Log.csv', types: [{ description: 'CSV', accept: { 'text/csv': ['.csv'] } }] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    const w = await handle.createWritable()
    await w.write(text)
    await w.close()
    store.set({ status: `Exported ${rows.length} measurements to ${handle.name}` })
  })
}
