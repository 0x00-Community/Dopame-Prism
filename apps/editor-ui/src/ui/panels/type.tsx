import { Fragment } from 'react'
import * as actions from '../../actions/index.ts'
import { isVerticalTypeTool, store, useApp, useDoc } from '../../state/store.ts'
import type { Rgb3, TextAlign, TextKerning, TextParagraph, TextSpec, TextStyle } from '../../model/types.ts'
import { FONTS, fontString, parseFont } from '../../paint/text.ts'
import { PARAGRAPH_KEYS, RUN_KEYS, styleAt, type RunStyle } from '../../model/textRuns.ts'
import { Check, ColorField, Dropdown, Icon, NumberField, Panel, type IconName } from '../widgets/widgets.tsx'
import type { MenuEntry } from '../widgets/popupMenu.tsx'
import {
  characterMenu,
  KerningField,
  OpenTypeToggles,
  RESET_CHARACTER,
  StyleToggles,
  useFontFeatures,
  type CharacterLook,
  type CharacterPatch,
} from './typeControls.tsx'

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
  readonly font: string
  readonly look: CharacterLook
  readonly kerning: TextKerning
  readonly hScale: number
  readonly vScale: number
  readonly shift: number
  readonly para: Required<TextParagraph>
}

function lookOf(at: RunStyle): CharacterLook {
  return {
    faux_bold: !!at.faux_bold,
    faux_italic: !!at.faux_italic,
    caps: at.caps ?? 'normal',
    position: at.position ?? 'normal',
    underline: !!at.underline,
    strike: !!at.strike,
    ligatures: at.ligatures ?? !at.tracking,
    contextual: at.contextual ?? true,
    dligatures: !!at.dligatures,
    swash: !!at.swash,
    stylistic: !!at.stylistic,
    titling: !!at.titling,
    ordinals: !!at.ordinals,
    fractions: !!at.fractions,
    oldstyle: !!at.oldstyle,
  }
}

function paragraphOf(p: TextParagraph): Required<TextParagraph> {
  return { indent_left: p.indent_left ?? 0, indent_right: p.indent_right ?? 0, indent_first: p.indent_first ?? 0, space_before: p.space_before ?? 0, space_after: p.space_after ?? 0 }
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
    const caret = edit?.sel ? edit.sel[0] : 0
    const at = styleAt(spec, caret)
    const before = edit?.sel && edit.sel[0] === edit.sel[1] && caret > 0 ? styleAt(spec, caret - 1) : at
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
      font: at.font,
      look: lookOf(at),
      kerning: before.kerning ?? 'metrics',
      hScale: at.h_scale ?? 100,
      vScale: at.v_scale ?? 100,
      shift: at.baseline_shift ?? 0,
      para: paragraphOf(spec),
    }
  }
  const c = t.character ?? {}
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
    font: fontString(t.family, t.style),
    look: lookOf({ tracking: t.tracking ?? 0, ...c }),
    kerning: c.kerning ?? 'metrics',
    hScale: c.h_scale ?? 100,
    vScale: c.v_scale ?? 100,
    shift: c.baseline_shift ?? 0,
    para: paragraphOf(t.paragraph ?? {}),
  }
}

const BASE_RUN_KEYS: ReadonlySet<string> = new Set(['font', 'size', 'color', 'tracking'])

function defaultsPatch(t: typeof store.state.typeSettings, patch: Partial<TextSpec> & RunStyle): Partial<typeof store.state.typeSettings> {
  const character: Record<string, unknown> = { ...t.character }
  const paragraph: Record<string, unknown> = { ...t.paragraph }
  let touched = false
  for (const [k, v] of Object.entries(patch)) {
    if ((RUN_KEYS as readonly string[]).includes(k) && !BASE_RUN_KEYS.has(k)) {
      character[k] = v
      touched = true
    } else if ((PARAGRAPH_KEYS as readonly string[]).includes(k)) {
      paragraph[k] = v
      touched = true
    }
  }
  return touched ? { character, paragraph } : {}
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
      ...(state.target === 'defaults' ? defaultsPatch(t, patch) : {}),
    },
  })
  if (state.target === 'edit') return actions.styleText(patch)
  if (state.target === 'layer' && store.doc) return actions.restyleTextLayer(store.doc.activeLayerId, patch, label)
  if (patch.color) store.set({ fg: [patch.color[0], patch.color[1], patch.color[2]] })
}

export function CharacterPage({ embedded = false }: { embedded?: boolean }) {
  const s = useTypeState()
  const set = (patch: Partial<TextSpec> & RunStyle) => apply(s, patch, 'Character')
  const tags = useFontFeatures(s.font)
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
        <span className="type-label" title="Kerning between characters">
          V<sub>A</sub>
        </span>
        <span className="type-wide">
          <KerningField value={s.kerning} set={set} />
        </span>
        <span className="type-label" title="Tracking (thousandths of an em)">
          VA
        </span>
        <NumberField value={s.tracking} min={-1000} max={10000} unit="‰" onChange={(tracking) => set({ tracking })} />
        <span className="type-label" title="Baseline shift">
          A<sup>a</sup>
        </span>
        <NumberField value={s.shift} min={-10000} max={10000} unit="px" onChange={(baseline_shift) => set({ baseline_shift })} />
        <span className="type-label" title="Vertical scale">
          ↕T
        </span>
        <NumberField value={s.vScale} min={1} max={1000} unit="%" onChange={(v_scale) => set({ v_scale })} />
        <span className="type-label" title="Horizontal scale">
          ↔T
        </span>
        <NumberField value={s.hScale} min={1} max={1000} unit="%" onChange={(h_scale) => set({ h_scale })} />
        <span className="type-label">Color</span>
        <span className="type-wide">
          <ColorField value={s.color} live={false} onChange={(color) => set({ color: [color[0], color[1], color[2]] })} />
        </span>
      </div>
      <StyleToggles look={s.look} set={set} />
      <OpenTypeToggles look={s.look} tags={tags} set={set} />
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

const SPACING: readonly { readonly key: keyof TextParagraph; readonly label: string; readonly title: string; readonly min: number }[] = [
  { key: 'indent_left', label: '→|', title: 'Indent left margin', min: -10000 },
  { key: 'indent_right', label: '|←', title: 'Indent right margin', min: -10000 },
  { key: 'indent_first', label: '→¶', title: 'Indent first line', min: -10000 },
  { key: 'space_before', label: '↥¶', title: 'Add space before paragraph', min: -10000 },
  { key: 'space_after', label: '↧¶', title: 'Add space after paragraph', min: -10000 },
]

const VERTICAL_TITLES: Partial<Record<keyof TextParagraph, string>> = { indent_left: 'Indent top margin', indent_right: 'Indent bottom margin' }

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
      <div className="type-grid">
        {SPACING.map((f) => (
          <Fragment key={f.key}>
            <span className="type-label" title={(s.vertical && VERTICAL_TITLES[f.key]) || f.title}>
              {f.label}
            </span>
            <NumberField value={s.para[f.key] ?? 0} min={f.min} max={10000} unit="px" title={(s.vertical && VERTICAL_TITLES[f.key]) || f.title} onChange={(v) => set({ [f.key]: v })} />
          </Fragment>
        ))}
      </div>
      {embedded ? null : <div className="props-sub">{s.paragraph ? JUSTIFY_NOTE : POINT_NOTE}</div>}
    </div>
  )
}

const RESET_PARAGRAPH: Required<TextParagraph> = { indent_left: 0, indent_right: 0, indent_first: 0, space_before: 0, space_after: 0 }

export function TypePanel() {
  const s = useTypeState()
  const tab = useApp((st) => st.tabs['type'] ?? 0)
  const tags = useFontFeatures(s.font)
  const pages = [<CharacterPage key="c" />, <ParagraphPage key="p" />]
  const setCharacter = (patch: CharacterPatch) => apply(s, patch, 'Character')
  const menu: MenuEntry[] =
    tab === 0
      ? characterMenu(s.look, tags, setCharacter, () => setCharacter(RESET_CHARACTER))
      : [{ label: 'Reset Paragraph', run: () => apply(s, { ...RESET_PARAGRAPH, align: 'left', justify: false }, 'Paragraph') }]
  return <Panel id="type" tabs={['Character', 'Paragraph']} pages={pages} menu={menu} />
}
