import { useEffect, useRef } from 'react'
import * as actions from '../../actions/index.ts'
import type { CaColor, CaRotation, Sampling } from '../../state/types.ts'
import { useApp } from '../../state/store.ts'
import { Section } from '../widgets/panel.tsx'
import { Check, Dropdown, Field, NumberField } from '../widgets/widgets.tsx'

const SAMPLING: readonly { id: Sampling; label: string }[] = [
  { id: 'auto', label: 'Auto' },
  { id: 'rectangular', label: 'Rectangular' },
  { id: 'custom', label: 'Custom' },
]

const COLOR: readonly { id: CaColor; label: string }[] = [
  { id: 'none', label: 'None' },
  { id: 'default', label: 'Default' },
  { id: 'high', label: 'High' },
  { id: 'very_high', label: 'Very High' },
]

const ROTATION: readonly { id: CaRotation; label: string }[] = [
  { id: 'none', label: 'None' },
  { id: 'low', label: 'Low' },
  { id: 'medium', label: 'Medium' },
  { id: 'high', label: 'High' },
  { id: 'full', label: 'Full' },
]

const OUTPUT: readonly { id: 'current' | 'new_layer'; label: string }[] = [
  { id: 'current', label: 'Current Layer' },
  { id: 'new_layer', label: 'New Layer' },
]

export function ContentAwareFillPanel() {
  const ca = useApp((s) => s.caFill)
  const box = useRef<HTMLDivElement>(null)
  const open = !!ca
  useEffect(() => {
    const el = box.current
    if (!el) return
    const stop = (e: Event) => e.stopPropagation()
    el.addEventListener('pointerdown', stop)
    el.addEventListener('wheel', stop)
    return () => {
      el.removeEventListener('pointerdown', stop)
      el.removeEventListener('wheel', stop)
    }
  }, [open])
  if (!ca) return null
  const set = actions.updateContentAwareFill
  return (
    <div ref={box} className="ca-fill-panel" role="dialog" aria-label="Content-Aware Fill">
      <div className="ca-fill-title">Content-Aware Fill</div>
      <div className="ca-fill-body">
        <Section id="caFill.sampling" title="Sampling Area Options">
          <div className="rows">
            <Field label="Area:">
              <Dropdown<Sampling> value={ca.sampling} options={SAMPLING} width={150} onChange={(sampling) => set({ sampling })} />
            </Field>
            <Field label="Brush:">
              <NumberField label="Sampling brush size" value={ca.brush} min={1} max={500} unit="px" onChange={(brush) => set({ brush })} />
            </Field>
          </div>
        </Section>
        <Section id="caFill.settings" title="Fill Settings">
          <div className="rows">
            <Field label="Color Adaptation:">
              <Dropdown<CaColor> value={ca.color} options={COLOR} width={150} onChange={(color) => set({ color })} />
            </Field>
            <Field label="Rotation Adaptation:">
              <Dropdown<CaRotation> value={ca.rotation} options={ROTATION} width={150} onChange={(rotation) => set({ rotation })} />
            </Field>
            <Field label="">
              <Check label="Scale" checked={ca.scale} onChange={(scale) => set({ scale })} />
            </Field>
            <Field label="">
              <Check label="Mirror" checked={ca.mirror} onChange={(mirror) => set({ mirror })} />
            </Field>
          </div>
        </Section>
        <Section id="caFill.output" title="Output Settings">
          <div className="rows">
            <Field label="Output To:">
              <Dropdown<'current' | 'new_layer'> value={ca.output} options={OUTPUT} width={150} onChange={(output) => set({ output })} />
            </Field>
          </div>
        </Section>
      </div>
      <div className="ca-fill-actions">
        <button className="small" onClick={() => actions.previewContentAwareFill()}>
          Preview
        </button>
        <span className="grow" />
        <button className="small" onClick={() => actions.cancelContentAwareFill()}>
          Cancel
        </button>
        <button className="small primary" onClick={() => actions.commitContentAwareFill()}>
          OK
        </button>
      </div>
    </div>
  )
}
