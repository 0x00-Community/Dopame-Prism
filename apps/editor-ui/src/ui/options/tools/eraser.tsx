import { useLayoutEffect } from 'react'
import { store, useApp } from '../../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../../widgets/widgets.tsx'
import { SizeField, type ToolOptionsProps } from './common.tsx'

export function BackgroundEraserOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const brush = useApp((s) => s.eraser)
  const bge = useApp((s) => s.bgEraser)
  const setBge = (patch: Partial<typeof bge>) => store.set((s) => ({ bgEraser: { ...s.bgEraser, ...patch } }))
  return (
    <>
      <SizeField size={brush.size} />
      <Field label="Sampling:">
        <Dropdown<'continuous' | 'once'> value={bge.sampling} options={[{ id: 'continuous', label: 'Continuous' }, { id: 'once', label: 'Once' }]} width={110} onChange={(sampling) => setBge({ sampling })} />
      </Field>
      <Field label="Limits:">
        <Dropdown<'contiguous' | 'discontiguous'> value={bge.limits} options={[{ id: 'contiguous', label: 'Contiguous' }, { id: 'discontiguous', label: 'Discontiguous' }]} width={130} onChange={(limits) => setBge({ limits })} />
      </Field>
      <Field label="Tolerance:">
        <Slider value={Math.round((bge.tolerance / 255) * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => setBge({ tolerance: Math.round((v / 100) * 255) })} width={90} />
      </Field>
      <Check label="Protect Foreground Color" checked={bge.protect} onChange={(protect) => setBge({ protect })} />
    </>
  )
}

export function MagicEraserOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const magic = useApp((s) => s.magicEraser)
  return (
    <>
      <Field label="Tolerance:">
        <Slider value={magic.tolerance} min={0} max={255} format={(v) => `${v}`} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, tolerance: v } }))} width={90} />
      </Field>
      <Check label="Anti-alias" checked={magic.antialias} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, antialias: v } }))} />
      <Check label="Contiguous" checked={magic.contiguous} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, contiguous: v } }))} />
      <Check label="Sample All Layers" checked={magic.allLayers} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, allLayers: v } }))} />
      <Field label="Opacity:">
        <Slider value={Math.round(magic.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ magicEraser: { ...s.magicEraser, opacity: v / 100 } }))} width={90} />
      </Field>
    </>
  )
}
