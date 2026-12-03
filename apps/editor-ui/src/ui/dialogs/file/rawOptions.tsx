import { useState } from 'react'
import { guessRawLayout, initialRawLayout, rawProblem, RAW_MAX_CHANNELS, RAW_MAX_SIDE, type RawByteOrder, type RawLayout } from '../../../model/rawLayout.ts'
import { store, useApp } from '../../../state/store.ts'
import { Check, Field, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame, Radios } from '../frame.tsx'

let last: RawLayout | null = null

export function RawOptionsDialog() {
  const pending = useApp((s) => s.rawOptions)
  const size = pending?.size ?? 0
  const [layout, setLayout] = useState<RawLayout>(() => (last && !rawProblem(size, last) ? last : initialRawLayout(size)))
  const [note, setNote] = useState<string | null>(null)
  const set = (patch: Partial<RawLayout>) => {
    setNote(null)
    setLayout((l) => ({ ...l, ...patch }))
  }
  const finish = (choice: RawLayout | null) => {
    store.set({ dialog: null, rawOptions: null })
    if (choice) last = choice
    pending?.resolve(choice)
  }
  const guess = () => {
    const guessed = guessRawLayout(size, layout)
    if (guessed) setLayout(guessed)
    setNote(guessed ? null : 'No layout with this channel count and depth fills the file exactly.')
  }
  if (!pending) return null
  const problem = rawProblem(size, layout)
  return (
    <DialogFrame
      title="Photoshop Raw Options"
      buttons={{
        ok: { label: 'OK', run: () => finish(layout), disabled: problem !== null },
        cancel: () => finish(null),
        more: [
          { label: 'Swap', run: () => set({ width: layout.height, height: layout.width }) },
          { label: 'Guess', run: guess },
        ],
      }}
    >
      <span>
        Describe “{pending.file}” ({size.toLocaleString('en-US')} bytes)
      </span>
      <Field label="Width:">
        <NumberField value={layout.width} min={1} max={RAW_MAX_SIDE} unit="pixels" width={80} onChange={(width) => set({ width: Math.round(width) })} />
      </Field>
      <Field label="Height:">
        <NumberField value={layout.height} min={1} max={RAW_MAX_SIDE} unit="pixels" width={80} onChange={(height) => set({ height: Math.round(height) })} />
      </Field>
      <Field label="Channels Count:">
        <NumberField value={layout.channels} min={1} max={RAW_MAX_CHANNELS} width={48} onChange={(channels) => set({ channels: Math.round(channels) })} />
      </Field>
      <Check label="Interleaved" checked={layout.interleaved} onChange={(interleaved) => set({ interleaved })} />
      <Field label="Depth:">
        <Radios<'8' | '16'>
          value={layout.depth === 16 ? '16' : '8'}
          options={[
            { id: '8', label: '8 Bits' },
            { id: '16', label: '16 Bits' },
          ]}
          onChange={(d) => set({ depth: d === '16' ? 16 : 8 })}
        />
      </Field>
      <Field label="Byte Order:">
        <Radios<RawByteOrder>
          value={layout.byteOrder}
          options={[
            { id: 'mac', label: 'Mac', disabled: layout.depth === 8 },
            { id: 'ibm', label: 'IBM PC', disabled: layout.depth === 8 },
          ]}
          onChange={(byteOrder) => set({ byteOrder })}
        />
      </Field>
      <Field label="Header Size:">
        <NumberField value={layout.header} min={0} max={Math.max(0, size)} unit="bytes" width={80} onChange={(header) => set({ header: Math.round(header) })} />
      </Field>
      <span className="muted">{note ?? problem ?? 'One channel opens as Grayscale and three as RGB; further channels become alpha channels.'}</span>
    </DialogFrame>
  )
}
