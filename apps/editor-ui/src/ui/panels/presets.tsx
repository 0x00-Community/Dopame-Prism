import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { allShapes } from '../../state/presets/customShapes.ts'
import { GRADIENT_PRESETS, gradientSwatch, resolveGradient, type GradientDef } from '../../model/gradient.ts'
import type { Pattern } from '../../model/patterns.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { ShapeIcon } from '../widgets/shapeGrid.tsx'
import { Icon, ImageCanvas, Panel } from '../widgets/widgets.tsx'

function patternThumb(p: Pattern, size: number): Uint8ClampedArray {
  const out = new Uint8ClampedArray(size * size * 4)
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
      const i = ((y % p.h) * p.w + (x % p.w)) * 4
      out.set(p.rgba.subarray(i, i + 4), (y * size + x) * 4)
    }
  }
  return out
}

function GradientsPage() {
  const doc = useDoc()
  const current = useApp((s) => s.gradient)
  const user = useApp((s) => s.gradientPresets)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const presets: readonly GradientDef[] = [...GRADIENT_PRESETS, ...user]
  const [picked, setPicked] = useState<string>(current.def.name)
  const pick = (def: GradientDef) => {
    setPicked(def.name)
    store.set((s) => ({ gradient: { ...s.gradient, def } }))
    const active = doc?.activeLayer
    if (active?.fill_layer?.kind === 'gradient') actions.updateFillLayer(active.id, actions.gradientFill(def))
  }
  const chosen = presets.find((d) => d.name === picked) ?? presets[0]!
  return (
    <div className="preset-page">
      <div className="preset-grid" role="listbox" aria-label="Gradients">
        {presets.map((def) => (
          <button key={def.name} role="option" aria-selected={def.name === picked} aria-label={def.name} title={def.name} className={def.name === picked ? 'preset-cell active' : 'preset-cell'} onClick={() => pick(def)}>
            <ImageCanvas width={40} height={40} data={gradientSwatch(40, 40, resolveGradient(def, false, fg, bg), null)} />
          </button>
        ))}
      </div>
      <footer className="panel-footer">
        <span className="muted preset-name">{chosen.name}</span>
        <span className="grow" />
        <button title="Create a gradient fill layer" aria-label="Create a gradient fill layer" disabled={!doc} onClick={() => actions.newPresetFillLayer(chosen.name, actions.gradientFill(chosen))}>
          <Icon name="plus" size={14} />
        </button>
      </footer>
    </div>
  )
}

function PatternsPage() {
  const doc = useDoc()
  const patterns = useApp((s) => s.patterns)
  const current = useApp((s) => s.patternStamp.patternId)
  const chosen = patterns.find((p) => p.id === current) ?? patterns[0]
  const pick = (p: Pattern) => {
    store.set((s) => ({ patternStamp: { ...s.patternStamp, patternId: p.id } }))
    const active = doc?.activeLayer
    if (active?.fill_layer?.kind === 'pattern') actions.updateFillLayer(active.id, actions.patternFill(p), p.rgba)
  }
  return (
    <div className="preset-page">
      <div className="preset-grid" role="listbox" aria-label="Patterns">
        {patterns.map((p) => (
          <button key={p.id} role="option" aria-selected={p.id === chosen?.id} aria-label={p.name} title={`${p.name} (${p.w} × ${p.h})`} className={p.id === chosen?.id ? 'preset-cell active' : 'preset-cell'} onClick={() => pick(p)}>
            <ImageCanvas width={40} height={40} data={patternThumb(p, 40)} />
          </button>
        ))}
      </div>
      <footer className="panel-footer">
        <span className="muted preset-name">{chosen ? `${chosen.name} (${chosen.w} × ${chosen.h})` : 'No patterns'}</span>
        <span className="grow" />
        <button
          title="Create a pattern fill layer"
          aria-label="Create a pattern fill layer"
          disabled={!doc || !chosen}
          onClick={() => chosen && actions.newPresetFillLayer(chosen.name, actions.patternFill(chosen), chosen.rgba)}
        >
          <Icon name="plus" size={14} />
        </button>
      </footer>
    </div>
  )
}

function ShapesPage() {
  const doc = useDoc()
  const user = useApp((s) => s.userShapes)
  const current = useApp((s) => s.customShape)
  const shapes = allShapes(user)
  const chosen = shapes.find((s) => s.id === current) ?? shapes[0]!
  const userShape = user.some((s) => s.id === chosen.id)
  return (
    <div className="preset-page">
      <div className="preset-grid" role="listbox" aria-label="Shapes">
        {shapes.map((s) => (
          <button key={s.id} role="option" aria-selected={s.id === chosen.id} aria-label={s.name} title={s.name} className={s.id === chosen.id ? 'preset-cell active' : 'preset-cell'} onClick={() => store.set({ customShape: s.id })}>
            <ShapeIcon shape={s} size={28} />
          </button>
        ))}
      </div>
      <footer className="panel-footer">
        <span className="muted preset-name">{chosen.name}</span>
        <span className="grow" />
        <button title="Create a shape layer" aria-label="Create a shape layer" disabled={!doc} onClick={() => actions.placeCustomShape(chosen.id)}>
          <Icon name="plus" size={14} />
        </button>
        <button title="Delete shape" aria-label="Delete shape" disabled={!userShape} onClick={() => actions.deleteCustomShape(chosen.id)}>
          <Icon name="trash" size={14} />
        </button>
      </footer>
    </div>
  )
}

export function GradientsPanel() {
  return <Panel id="gradients" tabs={['Gradients']} pages={[<GradientsPage key="g" />]} />
}

export function PatternsPanel() {
  return <Panel id="patterns" tabs={['Patterns']} pages={[<PatternsPage key="p" />]} />
}

export function ShapesPanel() {
  return <Panel id="shapes" tabs={['Shapes']} pages={[<ShapesPage key="s" />]} />
}
