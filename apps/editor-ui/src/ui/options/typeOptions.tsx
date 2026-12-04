import * as actions from '../../actions/index.ts'
import { isVerticalTypeTool, store, useApp } from '../../state/store.ts'
import { alignButtons } from '../panels/type.tsx'
import { rgbToHex } from '../../model/color.ts'
import { Dropdown, Field, Icon, NumberField } from '../widgets/widgets.tsx'
import { ANTIALIAS_MODES, antialiasOf, antialiasPatch, parseFont, type AntialiasMode } from '../../paint/text.ts'
import { FontFamilyField, FontStyleField, useStyleFor } from '../widgets/fontPicker.tsx'
import { textPatch } from './typePatch.ts'
import { styleAt } from '../../model/textRuns.ts'

export function TypeOptions() {
  const t = useApp((s) => s.typeSettings)
  const styleFor = useStyleFor()
  const edit = useApp((s) => s.textEdit)
  const fg = useApp((s) => s.fg)
  const layerText = useApp(() => {
    const layer = store.doc?.activeLayer
    return layer?.kind === 'text' ? (layer.text ?? null) : null
  })
  const source = edit ? edit.spec : layerText
  const at = source ? styleAt(source, edit?.sel ? edit.sel[0] : 0) : null
  const current = at ? parseFont(at.font) : { family: t.family, style: t.style }
  const size = at ? at.size : t.size
  const align = source ? source.align : t.align
  const leading = source ? source.leading : (t.leading ?? Math.round(t.size * 1.2))
  const tracking = at ? at.tracking : (t.tracking ?? 0)
  const justify = source ? !!source.justify : !!t.justify
  const paragraph = !source || !!source.box
  const vertical = useApp((s) => {
    const layer = s.textEdit ? null : store.doc?.activeLayer
    return s.textEdit ? !!s.textEdit.spec.vertical : layer?.kind === 'text' ? !!layer.text?.vertical : isVerticalTypeTool(s.tool)
  })
  const aa: AntialiasMode = source ? antialiasOf(source) : (t.aa ?? 'sharp')
  const setAa = (mode: AntialiasMode) => {
    store.set({ typeSettings: { ...store.state.typeSettings, aa: mode } })
    if (store.state.textEdit) actions.updateText(antialiasPatch(mode))
    else actions.restyleSelectedText(() => antialiasPatch(mode), `Anti-Alias ${ANTIALIAS_MODES.find((m) => m.id === mode)?.label ?? mode}`)
  }
  const set = (patch: Partial<typeof t>) => {
    const next = { ...t, ...patch, ...(patch.size && patch.leading === undefined ? { leading: undefined } : {}) }
    store.set({ typeSettings: next })
    const editing = store.state.textEdit
    if (editing) actions.styleText(textPatch(patch, current, !!editing.spec.box))
    else actions.restyleSelectedText((spec) => textPatch(patch, current, !!spec.box), 'Character')
  }
  return (
    <>
      <FontFamilyField value={current.family} width={150} onChange={(family) => set({ family, style: styleFor(family, current.style) })} />
      <FontStyleField family={current.family} value={current.style} width={130} onChange={(style) => set({ style })} />
      <Field label="Size:">
        <NumberField value={size} min={1} max={2000} unit="px" onChange={(v) => set({ size: v })} />
      </Field>
      <Field label="Anti-aliasing:">
        <Dropdown<AntialiasMode> value={aa} options={ANTIALIAS_MODES} width={90} onChange={setAa} />
      </Field>
      <span className="segmented compact">
        {alignButtons(vertical).map(([a, icon, title]) => (
          <span key={a} className={align === a && !justify ? 'active' : ''} title={title} onPointerUp={() => set({ align: a, justify: false })}>
            <Icon name={icon} size={13} />
          </span>
        ))}
        <span
          className={[justify ? 'active' : '', paragraph ? '' : 'disabled'].join(' ')}
          title="Justify last left (paragraph text)"
          onPointerUp={() => paragraph && set({ align: 'left', justify: true })}
        >
          <Icon name={vertical ? 'alignJustifyColumns' : 'alignJustify'} size={13} />
        </span>
      </span>
      <Field label="Leading:">
        <NumberField value={leading} min={1} max={5000} unit="px" onChange={(v) => set({ leading: v })} />
      </Field>
      <Field label="Tracking:">
        <NumberField value={tracking} min={-1000} max={10000} unit="‰" onChange={(v) => set({ tracking: v })} />
      </Field>
      <span className="gradient-swatch text-swatch" title="Text color (foreground)" style={{ background: rgbToHex(at ? at.color : fg) }} />
      <span className="grow" />
      {edit ? (
        <>
          <button className="small" title="Cancel current edits (Esc)" onPointerUp={() => actions.cancelText()}>
            <Icon name="x" size={13} />
          </button>
          <button className="small primary" title="Commit current edits (⌘Enter)" onPointerUp={() => actions.commitText()}>
            <Icon name="check" size={13} />
          </button>
        </>
      ) : null}
    </>
  )
}
