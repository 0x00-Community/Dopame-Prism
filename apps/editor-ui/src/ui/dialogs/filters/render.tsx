import { useEffect, useState } from 'react'
import { useApp, useDoc } from '../../../core/store.ts'
import type { FilterPreview, LensType } from '../../../core/types.ts'
import { Check, Field, ImageCanvas, Slider } from '../../widgets.tsx'
import { useEnter } from '../frame.tsx'
import { useFilterPreview, FilterDialog } from './shared.tsx'
import { useSticky } from '../../../core/sticky.ts'

export function FibersDialog() {
  const s = useSticky()
  const [variance, setVariance] = s(16)
  const [strength, setStrength] = s(4)
  const [seed, setSeed] = s(() => Math.floor(Math.random() * 2 ** 31))
  const [preview, setPreview] = s(true)
  const foreground = useApp((s) => s.fg)
  const background = useApp((s) => s.bg)
  const filter: FilterPreview = { kind: 'fibers', radius: 1, variance, strength, seed, foreground, background }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Fibers" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Variance:">
        <Slider value={variance} min={1} max={64} format={(v) => `${v}`} onChange={setVariance} width={220} />
      </Field>
      <Field label="Strength:">
        <Slider value={strength} min={1} max={64} format={(v) => `${v}`} onChange={setStrength} width={220} />
      </Field>
      <button onPointerUp={() => setSeed(Math.floor(Math.random() * 2 ** 31))}>Randomize</button>
    </FilterDialog>
  )
}

const LENSES: readonly { id: LensType; label: string }[] = [
  { id: 'zoom', label: '50-300mm Zoom' },
  { id: 'prime35', label: '35mm Prime' },
  { id: 'prime105', label: '105mm Prime' },
  { id: 'movie', label: 'Movie Prime' },
]

const THUMB = 240

export function LensFlareDialog() {
  const s = useSticky()
  const doc = useDoc()
  const w = doc?.snapshot.width ?? 1
  const h = doc?.snapshot.height ?? 1
  const [x, setX] = s(Math.round(w * 0.3))
  const [y, setY] = s(Math.round(h * 0.3))
  const [brightness, setBrightness] = s(100)
  const [lens, setLens] = s<LensType>('zoom')
  const [preview, setPreview] = s(true)
  const [thumb, setThumb] = useState<{ data: Uint8ClampedArray; w: number; h: number } | null>(null)
  useEffect(() => {
    if (!doc) return
    let level = 0
    while (level < 4 && Math.max(w, h) / 2 ** level > THUMB) level++
    const lw = Math.ceil(w / 2 ** level)
    const lh = Math.ceil(h / 2 ** level)
    void doc.readComposite({ x: 0, y: 0, w: lw, h: lh }, level, true).then((rgba) => setThumb({ data: new Uint8ClampedArray(rgba), w: lw, h: lh }))
  }, [doc])
  const filter: FilterPreview = { kind: 'lens_flare', radius: 1, flare: { x, y, brightness, lens } }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  const k = thumb ? Math.min(THUMB / thumb.w, THUMB / thumb.h) : 1
  return (
    <FilterDialog title="Lens Flare" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="muted">Flare Center</span>
      {thumb ? (
        <span
          className="flare-thumb"
          style={{ width: thumb.w * k, height: thumb.h * k }}
          onPointerDown={(e) => {
            const r = e.currentTarget.getBoundingClientRect()
            setX(Math.round(((e.clientX - r.left) / r.width) * w))
            setY(Math.round(((e.clientY - r.top) / r.height) * h))
          }}
        >
          <ImageCanvas width={thumb.w} height={thumb.h} data={thumb.data} />
          <span className="flare-cross" style={{ left: (x / w) * thumb.w * k, top: (y / h) * thumb.h * k }} />
        </span>
      ) : null}
      <Field label="Brightness:">
        <Slider value={brightness} min={10} max={300} format={(v) => `${v}%`} onChange={setBrightness} width={200} />
      </Field>
      <span className="muted">Lens Type</span>
      {LENSES.map((l) => (
        <Check key={l.id} label={l.label} checked={lens === l.id} onChange={() => setLens(l.id)} />
      ))}
    </FilterDialog>
  )
}
