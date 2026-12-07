import { useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { ARTBOARD_BACKGROUNDS, ARTBOARD_PRESETS, isArtboard } from '../../../model/artboard.ts'
import { bitDepth } from '../../../model/colorProfile.ts'
import { exportOutcome, outcomeText } from '../../../model/exportOutcome.ts'
import type { ArtboardBackground } from '../../../model/types.ts'
import { useDoc } from '../../../state/store.ts'
import { Dropdown, Field, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame, OutcomeLine, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

const CUSTOM = 'custom'
const BACKGROUND_LABELS: Record<ArtboardBackground, string> = { white: 'White', black: 'Black', transparent: 'Transparent', custom: 'Other' }

export function NewArtboardDialog() {
  const doc = useDoc()
  const keep = useDialogValues()
  const count = doc ? doc.layers.filter(isArtboard).length : 0
  const [name, setName] = useState(`Artboard ${count + 1}`)
  const [preset, setPreset] = keep<string>(ARTBOARD_PRESETS[0]!.name)
  const [w, setW] = keep(ARTBOARD_PRESETS[0]!.w)
  const [h, setH] = keep(ARTBOARD_PRESETS[0]!.h)
  const [background, setBackground] = keep<ArtboardBackground>('white')
  const run = () => {
    close()
    void actions.newArtboard(w, h, { name, background, ...(preset !== CUSTOM ? { preset } : {}) })
  }
  return (
    <DialogFrame title="New Artboard" className="new-artboard" body="dialog-body column adjust" buttons={{ ok: { label: 'OK', run } }}>
      <Field label="Name:">
        <input
          className="dialog-input"
          aria-label="Artboard name"
          value={name}
          onChange={(e) => setName(e.target.value)}
          onKeyDown={(e) => {
            if (e.key !== 'Enter' && e.key !== 'Escape') e.stopPropagation()
          }}
        />
      </Field>
      <Field label="Set Artboard to Preset:">
        <Dropdown<string>
          value={preset}
          options={[{ id: CUSTOM, label: 'Custom' }, ...ARTBOARD_PRESETS.map((p) => ({ id: p.name, label: `${p.name} (${p.w} × ${p.h})` }))]}
          width={230}
          onChange={(id) => {
            setPreset(id)
            const p = ARTBOARD_PRESETS.find((x) => x.name === id)
            if (p) {
              setW(p.w)
              setH(p.h)
            }
          }}
        />
      </Field>
      <Field label="Width:">
        <NumberField value={w} min={1} max={16384} unit="px" onChange={(v) => (setW(Math.round(v)), setPreset(CUSTOM))} />
      </Field>
      <Field label="Height:">
        <NumberField value={h} min={1} max={16384} unit="px" onChange={(v) => (setH(Math.round(v)), setPreset(CUSTOM))} />
      </Field>
      <Field label="Background:">
        <Dropdown<ArtboardBackground> value={background} options={ARTBOARD_BACKGROUNDS.filter((b) => b !== 'custom').map((b) => ({ id: b, label: BACKGROUND_LABELS[b] }))} width={130} onChange={setBackground} />
      </Field>
      <span className="muted">The artboard is placed to the right of the existing ones; the canvas grows to hold it.</span>
    </DialogFrame>
  )
}

export function ExportArtboardsDialog() {
  const doc = useDoc()
  const keep = useDialogValues()
  const [prefix, setPrefix] = keep('')
  const boards = doc ? doc.layers.filter(isArtboard) : []
  const outcome = exportOutcome({ format: 'png', depth: bitDepth(doc?.snapshot.color), profile: doc?.snapshot.color?.profile, convertSrgb: false, embedProfile: true })
  const run = () => {
    if (boards.length === 0) return
    close()
    void actions.exportArtboardsToFiles(prefix)
  }
  return (
    <DialogFrame title="Artboards to Files" className="export-artboards" body="dialog-body column adjust" buttons={{ ok: { label: 'Run…', run, disabled: boards.length === 0 } }}>
      <Field label="File Name Prefix:">
        <input
          className="dialog-input"
          aria-label="File Name Prefix"
          value={prefix}
          onChange={(e) => setPrefix(e.target.value)}
          onKeyDown={(e) => {
            if (e.key !== 'Enter' && e.key !== 'Escape') e.stopPropagation()
          }}
        />
      </Field>
      <OutcomeLine text={`Each file holds ${outcomeText(outcome)}.`} narrowed={outcome.narrowed} />
      <span className="muted">
        {boards.length === 0
          ? 'This document has no artboards.'
          : `${boards.length} artboard${boards.length === 1 ? '' : 's'} will be written as PNG (${prefix ? `${prefix}_` : ''}<artboard name>.png) into the folder you choose next. Each file holds the artboard's own content and background, cropped to the artboard; layers outside artboards are not included.`}
      </span>
    </DialogFrame>
  )
}
