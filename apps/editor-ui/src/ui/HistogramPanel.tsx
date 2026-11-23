import { useEffect, useRef, useState } from 'react'
import { useDoc } from '../core/store.ts'
import { Dropdown, Field, Panel } from './widgets.tsx'

type Channel = 'rgb' | 'red' | 'green' | 'blue' | 'luminosity' | 'colors'

const CHANNELS: readonly { id: Channel; label: string }[] = [
  { id: 'rgb', label: 'RGB' },
  { id: 'red', label: 'Red' },
  { id: 'green', label: 'Green' },
  { id: 'blue', label: 'Blue' },
  { id: 'luminosity', label: 'Luminosity' },
  { id: 'colors', label: 'Colors' },
]

type Bins = { r: Uint32Array; g: Uint32Array; b: Uint32Array; l: Uint32Array; level: number }

const MAX_PIXELS = 1 << 20

// Photoshop's Histogram panel (Expanded View): the image's histogram per channel with
// its statistics, from the composite at a level of at most about a million pixels
// (Photoshop's "cached data" when the level is above 0).
export function HistogramPanel() {
  const doc = useDoc()
  const [channel, setChannel] = useState<Channel>('rgb')
  const [bins, setBins] = useState<Bins | null>(null)
  const version = doc?.version ?? 0
  const ref = useRef<HTMLCanvasElement>(null)

  useEffect(() => {
    if (!doc) return
    let cancelled = false
    const timer = setTimeout(async () => {
      const { width, height } = doc.snapshot
      let level = 0
      while ((width * height) / 4 ** level > MAX_PIXELS && level < 4) level++
      const lw = Math.ceil(width / 2 ** level)
      const lh = Math.ceil(height / 2 ** level)
      const px = await doc.readComposite({ x: 0, y: 0, w: lw, h: lh }, level)
      if (cancelled) return
      const r = new Uint32Array(256)
      const g = new Uint32Array(256)
      const b = new Uint32Array(256)
      const l = new Uint32Array(256)
      for (let i = 0; i + 3 < px.length; i += 4) {
        if (px[i + 3] === 0) continue
        r[px[i]!]!++
        g[px[i + 1]!]!++
        b[px[i + 2]!]!++
        l[Math.round(0.299 * px[i]! + 0.587 * px[i + 1]! + 0.114 * px[i + 2]!)]!++
      }
      setBins({ r, g, b, l, level })
    }, 400)
    return () => {
      cancelled = true
      clearTimeout(timer)
    }
  }, [doc, version])

  const series = (): Array<{ data: Uint32Array; color: string }> => {
    if (!bins) return []
    if (channel === 'red') return [{ data: bins.r, color: '#e04a4a' }]
    if (channel === 'green') return [{ data: bins.g, color: '#4ac24a' }]
    if (channel === 'blue') return [{ data: bins.b, color: '#4a7ae0' }]
    if (channel === 'luminosity') return [{ data: bins.l, color: '#c8c8c8' }]
    if (channel === 'colors')
      return [
        { data: bins.r, color: 'rgba(224, 74, 74, 0.6)' },
        { data: bins.g, color: 'rgba(74, 194, 74, 0.6)' },
        { data: bins.b, color: 'rgba(74, 122, 224, 0.6)' },
      ]
    const sum = new Uint32Array(256)
    for (let i = 0; i < 256; i++) sum[i] = bins.r[i]! + bins.g[i]! + bins.b[i]!
    return [{ data: sum, color: '#c8c8c8' }]
  }

  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx) return
    canvas.width = 256
    canvas.height = 100
    ctx.fillStyle = '#1e1e1e'
    ctx.fillRect(0, 0, 256, 100)
    const all = series()
    if (all.length === 0) return
    const peaks = all.map(({ data }) => [...data].sort((a, b) => a - b)[Math.floor(255 * 0.995)] ?? 1)
    const top = Math.max(1, ...peaks)
    ctx.globalCompositeOperation = channel === 'colors' ? 'lighter' : 'source-over'
    for (const { data, color } of all) {
      ctx.fillStyle = color
      for (let i = 0; i < 256; i++) {
        const h = Math.min(100, (data[i]! / top) * 100)
        ctx.fillRect(i, 100 - h, 1, h)
      }
    }
    ctx.globalCompositeOperation = 'source-over'
  })

  if (!doc) return <Panel id="histogram" tabs={['Histogram']} pages={[<div key="none" className="empty">No document</div>]} />
  // Statistics of the shown channel (RGB / Colors: the luminosity, as Photoshop's RGB mean is close to it).
  const stats = (() => {
    if (!bins) return null
    const data = channel === 'red' ? bins.r : channel === 'green' ? bins.g : channel === 'blue' ? bins.b : bins.l
    let n = 0
    let sum = 0
    for (let i = 0; i < 256; i++) {
      n += data[i]!
      sum += i * data[i]!
    }
    if (n === 0) return null
    const mean = sum / n
    let v = 0
    let acc = 0
    let median = 0
    for (let i = 0; i < 256; i++) {
      v += data[i]! * (i - mean) ** 2
      acc += data[i]!
      if (acc * 2 < n) median = i + 1
    }
    return { mean, dev: Math.sqrt(v / n), median, n }
  })()
  const page = (
    <div className="histogram-panel">
      <Field label="Channel:">
        <Dropdown<Channel> value={channel} options={CHANNELS} width={130} onChange={setChannel} />
      </Field>
      <canvas ref={ref} className="histogram" />
      {stats ? (
        <div className="histogram-stats">
          <span>Mean:</span>
          <span className="mono">{stats.mean.toFixed(2)}</span>
          <span>Std Dev:</span>
          <span className="mono">{stats.dev.toFixed(2)}</span>
          <span>Median:</span>
          <span className="mono">{stats.median}</span>
          <span>Pixels:</span>
          <span className="mono">{stats.n}</span>
          {bins && bins.level > 0 ? <span className="muted histogram-cache">Cached Data Level: {2 ** bins.level}</span> : null}
        </div>
      ) : null}
    </div>
  )
  return <Panel id="histogram" tabs={['Histogram']} pages={[page]} />
}
