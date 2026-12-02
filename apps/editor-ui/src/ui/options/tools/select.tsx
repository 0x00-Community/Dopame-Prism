import { useLayoutEffect } from 'react'
import { store, useApp, useDoc } from '../../../state/store.ts'
import type { WandSettings } from '../../../state/slices/tools.ts'
import { Check, Dropdown, Field, Icon, NumberField } from '../../widgets/widgets.tsx'
import { SelectionModes, SelectSubjectButton } from '../selectionModes.tsx'
import { SelectAndMaskButton, SizeField, type ToolOptionsProps } from './common.tsx'

const STYLE_SIZES = { normal: {}, ratio: { styleW: 1, styleH: 1 }, size: { styleW: 64, styleH: 64 } } as const

const setWand = (patch: Partial<WandSettings>) => store.set((s) => ({ wand: { ...s.wand, ...patch } }))

export function MarqueeOptions({ tool, onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const select = useApp((s) => s.select)
  const doc = useDoc()
  const setSelect = (patch: Partial<typeof select>) => store.set((s) => ({ select: { ...s.select, ...patch } }))
  const styleUnit = select.style === 'size' ? { unit: 'px' } : {}
  return (
    <>
      <SelectionModes />
      <span className="options-divider" />
      <Field label="Feather:">
        <NumberField value={select.feather} min={0} max={250} unit="px" onChange={(v) => setSelect({ feather: v })} />
      </Field>
      <Check label="Anti-alias" checked={tool !== 'marquee' && select.antialias} disabled={tool === 'marquee'} onChange={(v) => setSelect({ antialias: v })} />
      {tool === 'magneticLasso' ? <MagneticOptions /> : null}
      {tool === 'marquee' || tool === 'ellipse' ? (
        <>
          <Field label="Style:">
            <Dropdown<'normal' | 'ratio' | 'size'>
              value={select.style}
              options={[
                { id: 'normal', label: 'Normal' },
                { id: 'ratio', label: 'Fixed Ratio' },
                { id: 'size', label: 'Fixed Size' },
              ]}
              width={110}
              onChange={(style) => setSelect({ style, ...STYLE_SIZES[style] })}
            />
          </Field>
          {select.style !== 'normal' ? (
            <>
              <Field label="Width:">
                <NumberField value={select.styleW} min={1} max={16384} {...styleUnit} onChange={(styleW) => setSelect({ styleW })} />
              </Field>
              <button className="icon-button" title="Swap height and width" onClick={() => setSelect({ styleW: select.styleH, styleH: select.styleW })}>
                <Icon name="swap" size={13} />
              </button>
              <Field label="Height:">
                <NumberField value={select.styleH} min={1} max={16384} {...styleUnit} onChange={(styleH) => setSelect({ styleH })} />
              </Field>
            </>
          ) : null}
        </>
      ) : null}
      <span className="options-divider" />
      <SelectAndMaskButton disabled={!doc?.selection} />
      {doc?.selection ? <span className="muted">{`${doc.selection.w} × ${doc.selection.h} px`}</span> : null}
    </>
  )
}

function MagneticOptions() {
  const m = useApp((s) => s.magnetic)
  const set = (patch: Partial<typeof m>) => store.set((s) => ({ magnetic: { ...s.magnetic, ...patch } }))
  return (
    <>
      <span className="options-divider" />
      <Field label="Width:">
        <NumberField value={m.width} min={1} max={256} unit="px" onChange={(width) => set({ width })} />
      </Field>
      <Field label="Contrast:">
        <NumberField value={m.contrast} min={1} max={100} unit="%" onChange={(contrast) => set({ contrast })} />
      </Field>
      <Field label="Frequency:">
        <NumberField value={m.frequency} min={0} max={100} onChange={(frequency) => set({ frequency })} />
      </Field>
    </>
  )
}

export function ObjectSelectionOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const objectSel = useApp((s) => s.objectSel)
  const wand = useApp((s) => s.wand)
  const doc = useDoc()
  return (
    <>
      <SelectionModes />
      <span className="options-divider" />
      <Field label="Mode:">
        <Dropdown<'rect' | 'lasso'>
          value={objectSel.mode}
          options={[
            { id: 'rect', label: 'Rectangle' },
            { id: 'lasso', label: 'Lasso' },
          ]}
          width={96}
          onChange={(mode) => store.set((s) => ({ objectSel: { ...s.objectSel, mode } }))}
        />
      </Field>
      <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
      <Check label="Hard Edge" checked={objectSel.hardEdge} onChange={(v) => store.set((s) => ({ objectSel: { ...s.objectSel, hardEdge: v } }))} />
      <Check label="Object Subtract" checked={objectSel.objectSubtract} onChange={(v) => store.set((s) => ({ objectSel: { ...s.objectSel, objectSubtract: v } }))} />
      <span className="options-divider" />
      <SelectSubjectButton />
      <SelectAndMaskButton disabled={!doc?.selection} />
    </>
  )
}

export function QuickSelectionOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const brush = useApp((s) => s.brush)
  const wand = useApp((s) => s.wand)
  const doc = useDoc()
  return (
    <>
      <SelectionModes />
      <span className="options-divider" />
      <SizeField size={brush.size} />
      <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
      <Check label="Enhance Edge" checked={wand.enhanceEdge === true} onChange={(v) => setWand({ enhanceEdge: v })} />
      <span className="options-divider" />
      <SelectSubjectButton />
      <SelectAndMaskButton disabled={!doc?.selection} />
      <span className="options-note muted">Drag over the area; Option subtracts</span>
    </>
  )
}

export function WandOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const wand = useApp((s) => s.wand)
  const doc = useDoc()
  return (
    <>
      <SelectionModes />
      <span className="options-divider" />
      <Field label="Tolerance:">
        <NumberField value={wand.tolerance} min={0} max={255} onChange={(v) => setWand({ tolerance: v })} />
      </Field>
      <Check label="Contiguous" checked={wand.contiguous} onChange={(v) => setWand({ contiguous: v })} />
      <Check label="Sample All Layers" checked={wand.allLayers} onChange={(v) => setWand({ allLayers: v })} />
      <span className="options-divider" />
      <SelectSubjectButton />
      <SelectAndMaskButton disabled={!doc?.selection} />
    </>
  )
}
