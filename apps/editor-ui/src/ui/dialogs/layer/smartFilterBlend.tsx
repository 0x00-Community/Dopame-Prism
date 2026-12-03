import { useEffect, useRef, useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { BLEND_MODES, type BlendMode } from '../../../model/types.ts'
import { Dropdown, Field, Slider } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'

export function SmartFilterBlendDialog() {
  const [target] = useState(() => store.state.filterBlend)
  const [start] = useState(() => {
    const f = target ? store.doc?.layers.find((n) => n.id === target.layerId)?.smart?.filters?.[target.index] : undefined
    return { mode: f?.blend ?? 'normal', opacity: Math.round((f?.opacity ?? 1) * 100) }
  })
  const [opacity, setOpacity] = useState(start.opacity)
  const [mode, setMode] = useState<BlendMode>(start.mode)
  const [preview, setPreview] = useState(true)
  const committed = useRef(false)
  const chain = useRef<Promise<void>>(Promise.resolve())
  const push = (o: number, m: BlendMode) => {
    if (!target) return
    chain.current = chain.current.then(() => {
      const first = !committed.current
      committed.current = true
      return actions.previewSmartFilterBlending(target, m, o / 100, first)
    })
  }
  useEffect(() => {
    if (preview && (committed.current || opacity !== start.opacity || mode !== start.mode)) push(opacity, mode)
  }, [opacity, mode, preview])
  const done = () => store.set({ dialog: null, filterBlend: null })
  const cancel = () => {
    done()
    if (committed.current) void chain.current.then(() => actions.cancelSmartFilterBlending())
  }
  const ok = () => {
    done()
    if ((!preview || !committed.current) && (opacity !== start.opacity || mode !== start.mode)) push(opacity, mode)
  }
  return (
    <DialogFrame title={`Blending Options (${target?.label ?? 'Smart Filter'})`} body="dialog-body column adjust" buttons={{ ok, preview: { checked: preview, onChange: setPreview }, cancel }}>
      <Field label="Mode:">
        <Dropdown<BlendMode> value={mode} options={BLEND_MODES} width={160} onChange={setMode} />
      </Field>
      <Field label="Opacity:">
        <Slider value={opacity} min={0} max={100} format={(v) => `${v}%`} onChange={setOpacity} width={220} />
      </Field>
    </DialogFrame>
  )
}
