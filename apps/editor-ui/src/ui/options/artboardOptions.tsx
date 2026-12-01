import * as actions from '../../actions/index.ts'
import { ARTBOARD_BACKGROUNDS, ARTBOARD_PRESETS, artboardOf } from '../../model/artboard.ts'
import type { ArtboardBackground } from '../../model/types.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { Dropdown, Field, Icon, NumberField } from '../widgets/widgets.tsx'

const CUSTOM = 'custom'
const BACKGROUND_LABELS: Record<ArtboardBackground, string> = { white: 'White', black: 'Black', transparent: 'Transparent', custom: 'Other' }

export function ArtboardOptions() {
  const doc = useDoc()
  const options = useApp((s) => s.artboardOptions)
  const board = doc ? artboardOf(doc.layers, doc.activeLayerId) : null
  const rect = board?.artboard.rect
  const presetId = board ? (ARTBOARD_PRESETS.find((p) => p.w === rect!.w && p.h === rect!.h)?.name ?? CUSTOM) : CUSTOM
  const background = board?.artboard.background ?? options.background
  const setSize = (w: number, h: number, preset?: string) => {
    if (!board || !rect) return
    void actions.setArtboard(board.id, { rect: { ...rect, w, h }, ...(preset !== undefined ? { preset } : {}) }, 'Resize Artboard')
  }
  return (
    <>
      <Field label="Size:">
        <Dropdown<string>
          value={presetId}
          options={[{ id: CUSTOM, label: 'Custom' }, ...ARTBOARD_PRESETS.map((p) => ({ id: p.name, label: `${p.name} (${p.w} × ${p.h})` }))]}
          width={210}
          onChange={(id) => {
            const p = ARTBOARD_PRESETS.find((x) => x.name === id)
            if (p) setSize(p.w, p.h, p.name)
          }}
        />
      </Field>
      <Field label="W:">
        <NumberField value={rect?.w ?? 0} min={1} max={16384} unit="px" onChange={(w) => rect && setSize(Math.round(w), rect.h, '')} />
      </Field>
      <Field label="H:">
        <NumberField value={rect?.h ?? 0} min={1} max={16384} unit="px" onChange={(h) => rect && setSize(rect.w, Math.round(h), '')} />
      </Field>
      <button className="small" title="Swap width and height" disabled={!rect} onClick={() => rect && setSize(rect.h, rect.w)}>
        <Icon name="rotateCw" size={13} />
      </button>
      <span className="options-divider" />
      <Field label="Background:">
        <Dropdown<ArtboardBackground>
          value={background}
          options={ARTBOARD_BACKGROUNDS.map((b) => ({ id: b, label: BACKGROUND_LABELS[b] }))}
          width={120}
          onChange={(bg) => {
            store.set({ artboardOptions: { ...options, background: bg } })
            if (board) void actions.setArtboard(board.id, { background: bg, ...(bg === 'custom' ? { color: options.color } : {}) })
          }}
        />
      </Field>
      {background === 'custom' ? (
        <input
          type="color"
          aria-label="Artboard background colour"
          value={`#${(board?.artboard.color ?? options.color).map((c) => c.toString(16).padStart(2, '0')).join('')}`}
          onChange={(e) => {
            const v = e.target.value
            const color = [1, 3, 5].map((i) => parseInt(v.slice(i, i + 2), 16)) as unknown as readonly [number, number, number]
            store.set({ artboardOptions: { ...options, color } })
            if (board) void actions.setArtboard(board.id, { background: 'custom', color })
          }}
        />
      ) : null}
      <span className="options-divider" />
      <button
        className="small"
        title="Add a new artboard next to the others"
        disabled={!doc}
        onClick={() => {
          const size = rect ?? { w: 1920, h: 1080 }
          void actions.newArtboard(size.w, size.h, { background: options.background, color: options.color })
        }}
      >
        Add New Artboard
      </button>
      <span className="options-note muted">{board ? board.name : 'Drag to create an artboard'}</span>
    </>
  )
}
