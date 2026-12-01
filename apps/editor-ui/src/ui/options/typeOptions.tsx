import * as actions from '../../actions/index.ts'
import { isVerticalTypeTool, store, useApp } from '../../state/store.ts'
import { alignButtons } from '../panels/type.tsx'
import { rgbToHex } from '../../model/color.ts'
import { Dropdown, Field, Icon, NumberField } from '../widgets/widgets.tsx'
import { ANTIALIAS_MODES, FONTS, antialiasOf, antialiasPatch, fontString, parseFont, type AntialiasMode } from '../../paint/text.ts'
import { styleAt } from '../../model/textRuns.ts'

const STYLES = ['Regular', 'Bold', 'Italic', 'Bold Italic'] as const

export function TypeOptions() {
  const t = useApp((s) => s.typeSettings)
  const edit = useApp((s) => s.textEdit)
  const fg = useApp((s) => s.fg)
  const at = edit ? styleAt(edit.spec, edit.sel ? edit.sel[0] : 0) : null
  const current = at ? parseFont(at.font) : { family: t.family, style: t.style }
  const size = at ? at.size : t.size
  const align = edit ? edit.spec.align : t.align
  const leading = edit ? edit.spec.leading : (t.leading ?? Math.round(t.size * 1.2))
  const tracking = at ? at.tracking : (t.tracking ?? 0)
  const justify = edit ? !!edit.spec.justify : !!t.justify
  const paragraph = !edit || !!edit.spec.box
  const vertical = useApp((s) => {
    const layer = s.textEdit ? null : store.doc?.activeLayer
    return s.textEdit ? !!s.textEdit.spec.vertical : layer?.kind === 'text' ? !!layer.text?.vertical : isVerticalTypeTool(s.tool)
  })
  const aa: AntialiasMode = edit ? antialiasOf(edit.spec) : (t.aa ?? 'sharp')
  const setAa = (mode: AntialiasMode) => {
    store.set({ typeSettings: { ...store.state.typeSettings, aa: mode } })
    if (store.state.textEdit) actions.updateText(antialiasPatch(mode))
  }
  const set = (patch: Partial<typeof t>) => {
    const next = { ...t, ...patch, ...(patch.size && patch.leading === undefined ? { leading: undefined } : {}) }
    store.set({ typeSettings: next })
    if (store.state.textEdit) {
      actions.styleText({
        ...(patch.family || patch.style ? { font: fontString(patch.family ?? current.family, patch.style ?? current.style) } : {}),
        ...(patch.size ? { size: patch.size, leading: Math.round(patch.size * 1.2) } : {}),
        ...(patch.align ? { align: patch.align } : {}),
        ...(patch.leading !== undefined ? { leading: patch.leading } : {}),
        ...(patch.tracking !== undefined ? { tracking: patch.tracking } : {}),
        ...(patch.justify !== undefined && store.state.textEdit.spec.box ? { justify: patch.justify } : {}),
      })
    }
  }
  return (
    <>
      <Dropdown value={current.family} options={FONTS.map((f) => ({ id: f, label: f }))} width={150} onChange={(family) => set({ family })} />
      <Dropdown value={current.style} options={STYLES.map((s) => ({ id: s, label: s }))} width={100} onChange={(style) => set({ style })} />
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
