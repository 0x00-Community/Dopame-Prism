import { useEffect, useState } from 'react'
import type { TextCharacter, TextKerning } from '../../model/types.ts'
import { fontFeatures } from '../../paint/text.ts'
import { Dropdown, NumberField } from '../widgets/widgets.tsx'
import type { MenuEntry } from '../widgets/popupMenu.tsx'

export type CharacterPatch = Omit<TextCharacter, 'font' | 'size' | 'color'>

export interface CharacterLook {
  readonly faux_bold: boolean
  readonly faux_italic: boolean
  readonly caps: 'normal' | 'small' | 'all'
  readonly position: 'normal' | 'super' | 'sub'
  readonly underline: boolean
  readonly strike: boolean
  readonly ligatures: boolean
  readonly contextual: boolean
  readonly dligatures: boolean
  readonly swash: boolean
  readonly stylistic: boolean
  readonly titling: boolean
  readonly ordinals: boolean
  readonly fractions: boolean
  readonly oldstyle: boolean
}

interface Toggle {
  readonly label: string
  readonly glyph: string
  readonly className?: string
  readonly on: (c: CharacterLook) => boolean
  readonly patch: (c: CharacterLook) => CharacterPatch
}

const STYLE_TOGGLES: readonly Toggle[] = [
  { label: 'Faux Bold', glyph: 'T', className: 'type-glyph-bold', on: (c) => c.faux_bold, patch: (c) => ({ faux_bold: !c.faux_bold }) },
  { label: 'Faux Italic', glyph: 'T', className: 'type-glyph-italic', on: (c) => c.faux_italic, patch: (c) => ({ faux_italic: !c.faux_italic }) },
  { label: 'All Caps', glyph: 'TT', on: (c) => c.caps === 'all', patch: (c) => ({ caps: c.caps === 'all' ? 'normal' : 'all' }) },
  { label: 'Small Caps', glyph: 'Tᴛ', on: (c) => c.caps === 'small', patch: (c) => ({ caps: c.caps === 'small' ? 'normal' : 'small' }) },
  { label: 'Superscript', glyph: 'T¹', on: (c) => c.position === 'super', patch: (c) => ({ position: c.position === 'super' ? 'normal' : 'super' }) },
  { label: 'Subscript', glyph: 'T₁', on: (c) => c.position === 'sub', patch: (c) => ({ position: c.position === 'sub' ? 'normal' : 'sub' }) },
  { label: 'Underline', glyph: 'T', className: 'type-glyph-underline', on: (c) => c.underline, patch: (c) => ({ underline: !c.underline }) },
  { label: 'Strikethrough', glyph: 'T', className: 'type-glyph-strike', on: (c) => c.strike, patch: (c) => ({ strike: !c.strike }) },
]

interface Feature extends Toggle {
  readonly tag: string
  readonly button: boolean
}

const FEATURES: readonly Feature[] = [
  { tag: 'liga', button: true, label: 'Standard Ligatures', glyph: 'fi', on: (c) => c.ligatures, patch: (c) => ({ ligatures: !c.ligatures }) },
  { tag: 'calt', button: true, label: 'Contextual Alternates', glyph: 'ơ', on: (c) => c.contextual, patch: (c) => ({ contextual: !c.contextual }) },
  { tag: 'dlig', button: true, label: 'Discretionary Ligatures', glyph: 'st', on: (c) => c.dligatures, patch: (c) => ({ dligatures: !c.dligatures }) },
  { tag: 'swsh', button: true, label: 'Swash', glyph: 'A', className: 'type-glyph-italic', on: (c) => c.swash, patch: (c) => ({ swash: !c.swash }) },
  { tag: 'onum', button: false, label: 'Oldstyle', glyph: '', on: (c) => c.oldstyle, patch: (c) => ({ oldstyle: !c.oldstyle }) },
  { tag: 'salt', button: true, label: 'Stylistic Alternates', glyph: 'aa', on: (c) => c.stylistic, patch: (c) => ({ stylistic: !c.stylistic }) },
  { tag: 'titl', button: true, label: 'Titling Alternates', glyph: 'T', on: (c) => c.titling, patch: (c) => ({ titling: !c.titling }) },
  { tag: 'ordn', button: true, label: 'Ordinals', glyph: '1ˢᵗ', on: (c) => c.ordinals, patch: (c) => ({ ordinals: !c.ordinals }) },
  { tag: 'frac', button: true, label: 'Fractions', glyph: '½', on: (c) => c.fractions, patch: (c) => ({ fractions: !c.fractions }) },
]

export function useFontFeatures(font: string): readonly string[] | null {
  const [state, setState] = useState<{ font: string; tags: readonly string[] } | null>(null)
  useEffect(() => {
    let live = true
    void fontFeatures(font).then((tags) => live && setState({ font, tags }))
    return () => {
      live = false
    }
  }, [font])
  return state?.font === font ? state.tags : null
}

function available(feature: Feature, tags: readonly string[] | null): boolean {
  return !tags || tags.includes(feature.tag)
}

function ToggleRow({ toggles, look, tags, set, label }: { toggles: readonly Toggle[]; look: CharacterLook; tags?: readonly string[] | null; set: (p: CharacterPatch) => void; label: string }) {
  return (
    <span className="segmented type-toggles" role="group" aria-label={label}>
      {toggles.map((t) => {
        const off = 'tag' in t && !available(t as Feature, tags ?? null) && !t.on(look)
        const title = off ? `${t.label} (not in this font)` : t.label
        return (
          <span
            key={t.label}
            role="button"
            aria-pressed={t.on(look)}
            aria-disabled={off}
            title={title}
            className={[t.on(look) ? 'active' : '', off ? 'disabled' : ''].join(' ')}
            onPointerUp={() => !off && set(t.patch(look))}
          >
            <span className={t.className}>{t.glyph}</span>
          </span>
        )
      })}
    </span>
  )
}

export function StyleToggles({ look, set }: { look: CharacterLook; set: (p: CharacterPatch) => void }) {
  return <ToggleRow toggles={STYLE_TOGGLES} look={look} set={set} label="Character style" />
}

export function OpenTypeToggles({ look, tags, set }: { look: CharacterLook; tags: readonly string[] | null; set: (p: CharacterPatch) => void }) {
  return <ToggleRow toggles={FEATURES.filter((f) => f.button)} look={look} tags={tags} set={set} label="OpenType features" />
}

type KerningMode = 'metrics' | 'optical' | 'manual'

const KERNING_MODES: readonly { id: KerningMode; label: string }[] = [
  { id: 'metrics', label: 'Metrics' },
  { id: 'optical', label: 'Optical' },
  { id: 'manual', label: 'Manual' },
]

export function KerningField({ value, set }: { value: TextKerning; set: (p: CharacterPatch) => void }) {
  const mode: KerningMode = typeof value === 'number' ? 'manual' : value
  return (
    <span className="type-kerning">
      <Dropdown value={mode} width={88} options={KERNING_MODES} label="Kerning" onChange={(m) => set({ kerning: m === 'manual' ? 0 : m })} />
      <NumberField
        value={typeof value === 'number' ? value : 0}
        min={-1000}
        max={10000}
        unit="‰"
        title="Manual kerning (thousandths of an em)"
        onChange={(kerning) => set({ kerning })}
      />
    </span>
  )
}

export function characterMenu(look: CharacterLook, tags: readonly string[] | null, set: (p: CharacterPatch) => void, reset: () => void): MenuEntry[] {
  const item = (t: Toggle, off = false): MenuEntry => ({ label: t.label, check: t.on(look), disabled: off, run: () => set(t.patch(look)) })
  return [
    ...STYLE_TOGGLES.map((t) => item(t)),
    'separator',
    { label: 'OpenType', disabled: true },
    ...FEATURES.map((f) => item(f, !available(f, tags) && !f.on(look))),
    'separator',
    { label: 'Reset Character', run: reset },
  ]
}

export const RESET_CHARACTER: CharacterPatch = {
  tracking: 0,
  baseline_shift: 0,
  faux_bold: false,
  faux_italic: false,
  underline: false,
  strike: false,
  kerning: 'metrics',
  h_scale: 100,
  v_scale: 100,
  caps: 'normal',
  position: 'normal',
  ligatures: undefined,
  dligatures: false,
  contextual: true,
  swash: false,
  stylistic: false,
  titling: false,
  ordinals: false,
  fractions: false,
  oldstyle: false,
}
