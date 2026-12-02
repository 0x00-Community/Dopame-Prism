import { useEffect, useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { useApp } from '../../../state/store.ts'
import { close, DialogFrame } from '../frame.tsx'
import { Check, ImageCanvas } from '../../widgets/widgets.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function NewBrushPresetDialog() {
  const user = useApp((s) => s.userBrushes)
  const keep = useDialogValues()
  const [name, setName] = keep(`Brush ${user.length + 1}`)
  const [size, setSize] = keep(true)
  const valid = name.trim().length > 0
  const ok = () => {
    if (!valid) return
    close()
    actions.saveBrushPreset(name.trim(), size)
  }
  return (
    <DialogFrame title="New Brush" buttons={{ ok: { run: ok, disabled: !valid } }}>
      <label className="dialog-form">
        <span>Name:</span>
        <input autoFocus aria-label="Name" value={name} onChange={(e) => setName(e.target.value)} onFocus={(e) => e.currentTarget.select()} />
      </label>
      <Check label="Capture Brush Size in Preset" checked={size} onChange={setSize} />
    </DialogFrame>
  )
}

export function DefineBrushDialog() {
  const user = useApp((s) => s.userBrushes)
  const keep = useDialogValues()
  const [name, setName] = keep(`Sampled Brush ${user.length + 1}`)
  const [tip, setTip] = useState<{ w: number; h: number; data: Uint8Array } | null | undefined>(undefined)
  useEffect(() => {
    void actions.sampleBrushTip().then((t) => {
      if (t) setTip(t)
      else close()
    })
  }, [])
  const valid = name.trim().length > 0 && !!tip
  const ok = () => {
    if (!valid || !tip) return
    close()
    actions.defineBrushPreset(name.trim(), tip)
  }
  const preview = tip ? previewPixels(tip) : null
  return (
    <DialogFrame title="Brush Name" body="dialog-body define-brush" buttons={{ ok: { run: ok, disabled: !valid } }}>
      <span className="define-brush-tip">
        {preview ? <ImageCanvas width={preview.w} height={preview.h} data={preview.data} /> : <span className="muted">Sampling…</span>}
        {tip ? <span className="muted">{Math.max(tip.w, tip.h)}</span> : null}
      </span>
      <label className="dialog-form">
        <span>Name:</span>
        <input autoFocus aria-label="Name" value={name} onChange={(e) => setName(e.target.value)} onFocus={(e) => e.currentTarget.select()} />
      </label>
    </DialogFrame>
  )
}

function previewPixels(tip: { w: number; h: number; data: Uint8Array }): { w: number; h: number; data: Uint8ClampedArray } {
  const scale = Math.min(1, 72 / Math.max(tip.w, tip.h))
  const w = Math.max(1, Math.round(tip.w * scale))
  const h = Math.max(1, Math.round(tip.h * scale))
  const data = new Uint8ClampedArray(w * h * 4)
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const c = tip.data[Math.min(tip.h - 1, Math.floor(y / scale)) * tip.w + Math.min(tip.w - 1, Math.floor(x / scale))]!
      const i = (y * w + x) * 4
      data[i] = data[i + 1] = data[i + 2] = 255 - c
      data[i + 3] = 255
    }
  }
  return { w, h, data }
}
