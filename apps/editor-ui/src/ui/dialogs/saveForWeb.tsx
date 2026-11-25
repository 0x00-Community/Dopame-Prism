import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field, NumberField, Slider } from '../widgets/widgets.tsx'
import { close, useCancel } from './frame.tsx'

type WebFormat = 'jpeg' | 'gif' | 'png'

interface WebSettings {
  readonly format: WebFormat
  readonly quality: number
  readonly colors: number
  readonly dither: boolean
  readonly transparency: boolean
}

const PRESETS: readonly { id: string; label: string; settings: WebSettings }[] = [
  { id: 'jpeg-high', label: 'JPEG High', settings: { format: 'jpeg', quality: 60, colors: 256, dither: true, transparency: false } },
  { id: 'jpeg-medium', label: 'JPEG Medium', settings: { format: 'jpeg', quality: 30, colors: 256, dither: true, transparency: false } },
  { id: 'jpeg-low', label: 'JPEG Low', settings: { format: 'jpeg', quality: 10, colors: 256, dither: true, transparency: false } },
  { id: 'gif-128', label: 'GIF 128 Dithered', settings: { format: 'gif', quality: 60, colors: 128, dither: true, transparency: true } },
  { id: 'gif-64', label: 'GIF 64 Dithered', settings: { format: 'gif', quality: 60, colors: 64, dither: true, transparency: true } },
  { id: 'gif-32', label: 'GIF 32 No Dither', settings: { format: 'gif', quality: 60, colors: 32, dither: false, transparency: true } },
  { id: 'png-24', label: 'PNG-24', settings: { format: 'png', quality: 60, colors: 256, dither: true, transparency: true } },
]

const COLORS = [256, 128, 64, 32, 16, 8, 4, 2]
const PANE_W = 360
const PANE_H = 300

interface Decoded {
  readonly bitmap: ImageBitmap
  readonly bytes: Uint8Array
  readonly ms: number
}

function kb(n: number): string {
  return n >= 1024 * 1024 ? `${(n / 1024 / 1024).toFixed(2)} MB` : `${(n / 1024).toFixed(1)} KB`
}

function Pane({ image, zoom, pan, onPan, label }: { image: ImageBitmap | null; zoom: 'fit' | '100'; pan: { x: number; y: number }; onPan: (p: { x: number; y: number }) => void; label: string }) {
  const ref = useRef<HTMLCanvasElement>(null)
  const drag = useRef<{ x: number; y: number; pan: { x: number; y: number } } | null>(null)
  useEffect(() => {
    const c = ref.current
    if (!c) return
    const dpr = window.devicePixelRatio || 1
    c.width = PANE_W * dpr
    c.height = PANE_H * dpr
    const g = c.getContext('2d')!
    g.setTransform(dpr, 0, 0, dpr, 0, 0)
    for (let y = 0; y < PANE_H; y += 8) for (let x = 0; x < PANE_W; x += 8) {
      g.fillStyle = ((x + y) / 8) % 2 ? '#cccccc' : '#ffffff'
      g.fillRect(x, y, 8, 8)
    }
    if (!image) return
    const k = zoom === 'fit' ? Math.min(PANE_W / image.width, PANE_H / image.height, 1) : 1 / dpr
    const w = image.width * k
    const h = image.height * k
    g.imageSmoothingEnabled = zoom === 'fit'
    g.drawImage(image, Math.round((PANE_W - w) / 2 + (zoom === 'fit' ? 0 : pan.x)), Math.round((PANE_H - h) / 2 + (zoom === 'fit' ? 0 : pan.y)), w, h)
  }, [image, zoom, pan])
  return (
    <div className="sfw-pane">
      <canvas
        ref={ref}
        style={{ width: PANE_W, height: PANE_H }}
        aria-label={`${label} preview`}
        onPointerDown={(e) => {
          drag.current = { x: e.clientX, y: e.clientY, pan }
          e.currentTarget.setPointerCapture(e.pointerId)
        }}
        onPointerMove={(e) => {
          const d = drag.current
          if (d) onPan({ x: d.pan.x + e.clientX - d.x, y: d.pan.y + e.clientY - d.y })
        }}
        onPointerUp={() => {
          drag.current = null
        }}
      />
    </div>
  )
}

export function SaveForWebDialog() {
  const doc = useDoc()
  const dw = doc?.snapshot.width ?? 1
  const dh = doc?.snapshot.height ?? 1
  const [preset, setPreset] = useState('jpeg-high')
  const [s, setS] = useState<WebSettings>(PRESETS[0]!.settings)
  const [width, setWidth] = useState(dw)
  const height = Math.max(1, Math.round((width * dh) / dw))
  const [zoom, setZoom] = useState<'fit' | '100'>('fit')
  const [pan, setPan] = useState({ x: 0, y: 0 })
  const [original, setOriginal] = useState<ImageBitmap | null>(null)
  const [optimized, setOptimized] = useState<Decoded | null>(null)
  const [busy, setBusy] = useState(false)
  useEffect(() => () => original?.close(), [original])
  useEffect(() => () => optimized?.bitmap.close(), [optimized])
  const set = (patch: Partial<WebSettings>) => {
    setPreset('custom')
    setS((v) => ({ ...v, ...patch }))
  }
  useEffect(() => {
    if (!doc) return
    let live = true
    const t = setTimeout(() => {
      void actions.exportBytes(doc, 'png', 100, { width, height, convert_srgb: true, embed_profile: false }).then(async (bytes) => {
        const bitmap = await createImageBitmap(new Blob([bytes as Uint8Array<ArrayBuffer>]))
        if (live) setOriginal(bitmap)
        else bitmap.close()
      })
    }, 150)
    return () => {
      live = false
      clearTimeout(t)
    }
  }, [doc, width, height])
  useEffect(() => {
    if (!doc) return
    let live = true
    setBusy(true)
    const t = setTimeout(() => {
      const t0 = performance.now()
      const matte = s.format !== 'jpeg' && !s.transparency ? { matte: [255, 255, 255] as const } : {}
      void actions
        .exportBytes(doc, s.format, s.quality, { width, height, convert_srgb: true, embed_profile: false, colors: s.colors, dither: s.dither, ...matte })
        .then(async (bytes) => {
          const bitmap = await createImageBitmap(new Blob([bytes as Uint8Array<ArrayBuffer>]))
          if (live) {
            setOptimized({ bitmap, bytes, ms: performance.now() - t0 })
            setBusy(false)
          } else bitmap.close()
        })
        .catch(() => live && setBusy(false))
    }, 300)
    return () => {
      live = false
      clearTimeout(t)
    }
  }, [doc, s, width, height])
  useCancel(close)
  const name = doc?.snapshot.name ?? 'Untitled'
  const save = () => {
    if (!optimized) return
    const bytes = optimized.bytes
    close()
    void actions.saveBytes(name, s.format, bytes)
  }
  const seconds = optimized ? Math.max(1, Math.ceil((optimized.bytes.length * 8) / 2_000_000)) : 0
  const label = s.format === 'jpeg' ? `JPEG · quality ${s.quality}` : s.format === 'gif' ? `GIF · ${s.colors} colors${s.dither ? ', dithered' : ''}` : 'PNG-24'
  return (
    <div className="dialog-backdrop">
      <div className="dialog sfw">
        <div className="dialog-title">Save for Web (Legacy) — 2-Up</div>
        <div className="sfw-body">
          <div className="sfw-views">
            <div className="sfw-pair">
              <div>
                <Pane image={original} zoom={zoom} pan={pan} onPan={setPan} label="Original" />
                <div className="sfw-info">
                  <span>Original: “{name}”</span>
                  <span className="muted">
                    {width} × {height} px
                  </span>
                </div>
              </div>
              <div>
                <Pane image={optimized?.bitmap ?? null} zoom={zoom} pan={pan} onPan={setPan} label="Optimized" />
                <div className="sfw-info">
                  <span>{label}</span>
                  <span className="muted" aria-label="Optimized size">
                    {busy ? 'Optimizing…' : optimized ? `${kb(optimized.bytes.length)} · ${seconds} sec @ 2 Mbps · encoded in ${Math.round(optimized.ms)} ms` : ''}
                  </span>
                </div>
              </div>
            </div>
            <div className="sfw-zoom">
              <Dropdown<'fit' | '100'>
                value={zoom}
                options={[
                  { id: 'fit', label: 'Fit on Screen' },
                  { id: '100', label: '100%' },
                ]}
                width={130}
                onChange={(z) => {
                  setZoom(z)
                  setPan({ x: 0, y: 0 })
                }}
              />
              <span className="muted">{zoom === '100' ? 'Drag a preview to pan both.' : ''}</span>
            </div>
          </div>
          <div className="dialog-body column adjust sfw-settings">
            <Field label="Preset:">
              <Dropdown<string>
                value={preset}
                options={[...PRESETS.map((p) => ({ id: p.id, label: p.label })), ...(preset === 'custom' ? [{ id: 'custom', label: '[Unnamed]' }] : [])]}
                width={170}
                onChange={(id) => {
                  const p = PRESETS.find((x) => x.id === id)
                  if (!p) return
                  setPreset(id)
                  setS(p.settings)
                }}
              />
            </Field>
            <Field label="Format:">
              <Dropdown<WebFormat>
                value={s.format}
                options={[
                  { id: 'jpeg', label: 'JPEG' },
                  { id: 'gif', label: 'GIF' },
                  { id: 'png', label: 'PNG-24' },
                ]}
                width={170}
                onChange={(format) => set({ format })}
              />
            </Field>
            {s.format === 'jpeg' ? (
              <Field label="Quality:">
                <Slider value={s.quality} min={1} max={100} format={(v) => String(v)} onChange={(quality) => set({ quality })} width={120} />
              </Field>
            ) : null}
            {s.format === 'gif' ? (
              <>
                <Field label="Colors:">
                  <Dropdown<string> value={String(s.colors)} options={COLORS.map((c) => ({ id: String(c), label: String(c) }))} width={90} onChange={(c) => set({ colors: Number(c) })} />
                </Field>
                <Check label="Dither" checked={s.dither} onChange={(dither) => set({ dither })} />
              </>
            ) : null}
            {s.format !== 'jpeg' ? <Check label="Transparency" checked={s.transparency} onChange={(transparency) => set({ transparency })} /> : null}
            <span className="dialog-section">Image Size</span>
            <Field label="W:">
              <NumberField label="Web width" value={width} min={1} max={dw * 4} width={80} onChange={setWidth} />
              <span className="muted">px</span>
            </Field>
            <Field label="H:">
              <span className="sfw-height">{height}</span>
              <span className="muted">px</span>
            </Field>
            <Field label="Percent:">
              <NumberField label="Web percent" value={Math.round((width / dw) * 1000) / 10} min={1} max={400} width={80} onChange={(p) => setWidth(Math.max(1, Math.round((dw * p) / 100)))} />
              <span className="muted">%</span>
            </Field>
          </div>
        </div>
        <div className="dialog-actions">
          <button className="primary" disabled={!optimized || busy} onPointerUp={save}>
            Save…
          </button>
          <button onPointerUp={close}>Cancel</button>
        </div>
      </div>
    </div>
  )
}
