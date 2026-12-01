import * as actions from '../../actions/index.ts'
import { isVerticalTypeTool, store, useApp, useDoc } from '../../state/store.ts'
import type { Rgb3, TextAlign, TextSpec, TextStyle } from '../../model/types.ts'
import { FONTS, fontString, parseFont } from '../../paint/text.ts'
import { styleAt, type RunStyle } from '../../model/textRuns.ts'
import { Check, ColorField, Dropdown, Icon, NumberField, Panel, type IconName } from '../widgets/widgets.tsx'

const STYLES: readonly TextStyle[] = ['Regular', 'Bold', 'Italic', 'Bold Italic']

const TARGET_NOTES = {
  layer: 'Applies to the selected type layer',
  edit: 'Applies to the selected characters, or to all the text when nothing is selected',
  defaults: 'Settings for the next type layer',
} as const

const JUSTIFY_NOTE = 'Justify spreads every line but the last to the text box.'
const POINT_NOTE = 'Point text: drag a box with the Type tool to justify.'

interface TypeState {
  readonly family: string
  readonly style: TextStyle
  readonly size: number
  readonly leading: number
  readonly tracking: number
  readonly color: Rgb3
  readonly align: TextAlign
  readonly justify: boolean
  readonly paragraph: boolean
  readonly vertical: boolean
  readonly uprightRoman: boolean
  readonly tcy: boolean
  readonly target: 'edit' | 'layer' | 'defaults'
}

function useTypeState(): TypeState {
  const t = useApp((s) => s.typeSettings)
  const edit = useApp((s) => s.textEdit)
  const fg = useApp((s) => s.fg)
  const tool = useApp((s) => s.tool)
  const doc = useDoc()
  const layer = doc?.activeLayer?.kind === 'text' ? doc.activeLayer.text : undefined
  const spec: TextSpec | undefined = edit?.spec ?? layer
  if (spec) {
    const at = styleAt(spec, edit?.sel ? edit.sel[0] : 0)
    const f = parseFont(at.font)
    return {
      family: f.family,
      style: f.style,
      size: at.size,
      leading: spec.leading,
      tracking: at.tracking,
      color: [at.color[0], at.color[1], at.color[2]],
      align: spec.align,
      justify: !!spec.justify,
      paragraph: !!spec.box,
      vertical: !!spec.vertical,
      uprightRoman: !!at.upright_roman,
      tcy: !!at.tcy,
      target: edit ? 'edit' : 'layer',
    }
  }
  return {
    family: t.family,
    style: t.style,
    size: t.size,
    leading: t.leading ?? Math.round(t.size * 1.2),
    tracking: t.tracking ?? 0,
    color: [fg[0], fg[1], fg[2]],
    align: t.align,
    justify: !!t.justify,
    paragraph: true,
    vertical: isVerticalTypeTool(tool),
    uprightRoman: false,
    tcy: false,
    target: 'defaults',
  }
}

function apply(state: TypeState, patch: Partial<TextSpec> & RunStyle, label: string): void {
  const t = store.state.typeSettings
  const font = patch.font ? parseFont(patch.font) : null
  store.set({
    typeSettings: {
      ...t,
      ...(font ? { family: font.family, style: font.style } : {}),
      ...(patch.size !== undefined ? { size: patch.size } : {}),
      ...(patch.leading !== undefined ? { leading: patch.leading } : {}),
      ...(patch.tracking !== undefined ? { tracking: patch.tracking } : {}),
      ...(patch.align !== undefined ? { align: patch.align } : {}),
      ...(patch.justify !== undefined ? { justify: patch.justify } : {}),
    },
  })
  if (state.target === 'edit') return actions.styleText(patch)
  if (state.target === 'layer' && store.doc) return actions.restyleTextLayer(store.doc.activeLayerId, patch, label)
  if (patch.color) store.set({ fg: [patch.color[0], patch.color[1], patch.color[2]] })
}

export function CharacterPage({ embedded = false }: { embedded?: boolean }) {
  const s = useTypeState()
  const set = (patch: Partial<TextSpec> & RunStyle) => apply(s, patch, 'Character')
  return (
    <div className="type-panel">
      <div className="type-row">
        <Dropdown
          value={s.family}
          options={FONTS.map((f) => ({ id: f, label: f }))}
          width={150}
          onChange={(family) => set({ font: fontString(family, s.style) })}
        />
        <Dropdown
          value={s.style}
          options={STYLES.map((v) => ({ id: v, label: v }))}
          width={96}
          onChange={(style) => set({ font: fontString(s.family, style) })}
        />
      </div>
      <div className="type-grid">
        <span className="type-label" title="Font size">
          T<sub>T</sub>
        </span>
        <NumberField value={s.size} min={1} max={2000} unit="px" onChange={(size) => set({ size, leading: Math.round(size * 1.2) })} />
        <span className="type-label" title="Leading">
          A<sub>A</sub>
        </span>
        <NumberField value={s.leading} min={1} max={5000} unit="px" onChange={(leading) => set({ leading })} />
        <span className="type-label" title="Tracking (thousandths of an em)">
          VA
        </span>
        <span className="type-wide">
          <NumberField value={s.tracking} min={-1000} max={10000} unit="‰" onChange={(tracking) => set({ tracking })} />
        </span>
        <span className="type-label">Color</span>
        <ColorField value={s.color} live={false} onChange={(color) => set({ color: [color[0], color[1], color[2]] })} />
      </div>
      {s.vertical && s.target !== 'defaults' ? (
        <>
          <div className="type-row">
            <Check label="Standard Vertical Roman Alignment" checked={s.uprightRoman} onChange={(upright_roman) => set({ upright_roman, ...(upright_roman ? { tcy: false } : {}) })} />
          </div>
          <div className="type-row">
            <Check label="Tate-Chu-Yoko" checked={s.tcy} onChange={(tcy) => set({ tcy, ...(tcy ? { upright_roman: false } : {}) })} />
          </div>
        </>
      ) : null}
      {embedded ? null : <div className="props-sub">{TARGET_NOTES[s.target]}</div>}
    </div>
  )
}

export function alignButtons(vertical: boolean): ReadonlyArray<readonly [TextAlign, IconName, string]> {
  return vertical
    ? [
        ['left', 'alignTop', 'Top align text'],
        ['center', 'alignMiddle', 'Center text'],
        ['right', 'alignBottom', 'Bottom align text'],
      ]
    : [
        ['left', 'alignLeft', 'Left align text'],
        ['center', 'alignCenter', 'Center text'],
        ['right', 'alignRight', 'Right align text'],
      ]
}

export function ParagraphPage({ embedded = false }: { embedded?: boolean }) {
  const s = useTypeState()
  const set = (patch: Partial<TextSpec>) => apply(s, patch, 'Paragraph')
  const aligns = alignButtons(s.vertical)
  return (
    <div className="type-panel">
      <span className="segmented">
        {aligns.map(([a, icon, title]) => (
          <span key={a} className={s.align === a && !s.justify ? 'active' : ''} title={title} onPointerUp={() => set({ align: a, justify: false })}>
            <Icon name={icon} size={14} />
          </span>
        ))}
        <span
          className={[s.justify ? 'active' : '', s.paragraph ? '' : 'disabled'].join(' ')}
          title="Justify last left (paragraph text)"
          onPointerUp={() => s.paragraph && set({ align: 'left', justify: true })}
        >
          <Icon name={s.vertical ? 'alignJustifyColumns' : 'alignJustify'} size={14} />
        </span>
      </span>
      {embedded ? null : <div className="props-sub">{s.paragraph ? JUSTIFY_NOTE : POINT_NOTE}</div>}
    </div>
  )
}

export function TypePanel() {
  const pages = [<CharacterPage key="c" />, <ParagraphPage key="p" />]
  return <Panel id="type" tabs={['Character', 'Paragraph']} pages={pages} />
}
