import { useEffect, useRef } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useDoc } from '../../../state/store.ts'
import { NO_WARP, TEXT_WARP_STYLES, type TextWarp, type TextWarpStyle } from '../../../model/geometry/warpStyles.ts'
import { Dropdown, Field, Slider } from '../../widgets/widgets.tsx'
import { DialogFrame, close, Radios } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'
import { notify } from '../../../state/notify.ts'

export function WarpTextDialog() {
  const doc = useDoc()
  const layer = doc?.activeLayer
  const id = layer?.kind === 'text' ? layer.id : null
  const original = useRef<TextWarp>(layer?.text?.warp ?? NO_WARP)
  const keep = useDialogValues()
  const [warp, setWarp] = keep<TextWarp>(original.current)
  const set = (patch: Partial<TextWarp>) => setWarp((w) => ({ ...w, ...patch }))
  const changed = JSON.stringify(warp) !== JSON.stringify(original.current)
  useEffect(() => {
    if (!id) return
    const timer = setTimeout(() => {
      void (async () => {
        const next = changed ? await actions.warpTextEdit(id, warp) : null
        await actions.previewWorkerOp('Warp Text', next?.edit ?? null, next?.bin)
      })()
    }, 60)
    return () => clearTimeout(timer)
  }, [id, JSON.stringify(warp)])
  const ok = () => {
    close()
    if (!id || !changed) {
      void actions.previewWorkerOp('Warp Text', null)
      return
    }
    void actions.warpTextEdit(id, warp).then((next) => (next ? actions.finishWorkerOp('Warp Text', next.edit, next.bin) : undefined))
  }
  const cancel = () => {
    close()
    void actions.previewWorkerOp('Warp Text', null)
  }
  const off = warp.style === 'none'
  const pct = (label: string, value: number, apply: (v: number) => void) => (
    <Field label={label}>
      <Slider value={Math.round(value * 100)} min={-100} max={100} format={(v) => `${v}%`} onChange={(v) => apply(v / 100)} width={200} />
    </Field>
  )
  if (!id) {
    store.set({ dialog: null })
    notify('refusal', 'Select a type layer to warp its text.')
    return null
  }
  return (
    <DialogFrame title="Warp Text" className="warp-text" buttons={{ ok, cancel }}>
      <Field label="Style:">
        <Dropdown<TextWarpStyle>
          value={warp.style}
          options={TEXT_WARP_STYLES}
          onChange={(style) => set(style === 'none' ? { style } : { style, bend: warp.style === 'none' ? 0.5 : warp.bend })}
          width={180}
        />
      </Field>
      <div className={off ? 'warp-text-controls disabled' : 'warp-text-controls'}>
        <Radios
          value={warp.orientation}
          options={[
            { id: 'horizontal', label: 'Horizontal', disabled: off },
            { id: 'vertical', label: 'Vertical', disabled: off },
          ]}
          onChange={(orientation) => set({ orientation })}
        />
        <div className="rows">
          {pct('Bend:', warp.bend, (bend) => set({ bend }))}
          {pct('Horizontal Distortion:', warp.horizontal, (horizontal) => set({ horizontal }))}
          {pct('Vertical Distortion:', warp.vertical, (vertical) => set({ vertical }))}
        </div>
      </div>
    </DialogFrame>
  )
}
