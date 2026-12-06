import { restyleTextLayer, styleText } from './text.ts'
import { store } from '../../state/store.ts'
import type { Rgb, TextAlign, TextCharacter, TextParagraph, TextSpec } from '../../model/types.ts'
import { PARAGRAPH_KEYS, RUN_KEYS, styleAt } from '../../model/textRuns.ts'
import { notify } from '../../state/notify.ts'
import { persisted } from '../../platform/storage.ts'

export interface CharacterStyle extends Omit<TextCharacter, 'font' | 'size' | 'color' | 'tracking'> {
  readonly name: string
  readonly font?: string
  readonly size?: number
  readonly leading?: number
  readonly tracking?: number
  readonly color?: Rgb
  readonly user?: boolean
}

export interface ParagraphStyle extends TextParagraph {
  readonly name: string
  readonly align?: TextAlign
  readonly justify?: boolean
  readonly user?: boolean
}

const KEY = 'dopame.textStyles'

export const BUILTIN_CHARACTER: readonly CharacterStyle[] = [
  { name: 'Heading', font: 'bold "Helvetica"', size: 72, leading: 86 },
  { name: 'Subheading', font: 'bold "Helvetica"', size: 40, leading: 48 },
  { name: 'Body', font: '"Helvetica"', size: 24, leading: 32 },
  { name: 'Caption', font: 'italic "Helvetica"', size: 16, leading: 20, color: [110, 110, 110] },
  { name: 'Serif Display', font: '"Georgia"', size: 64, leading: 76, tracking: 20 },
]

export const BUILTIN_PARAGRAPH: readonly ParagraphStyle[] = [
  { name: 'Align Left', align: 'left', justify: false },
  { name: 'Centered', align: 'center', justify: false },
  { name: 'Align Right', align: 'right', justify: false },
  { name: 'Justified', align: 'left', justify: true },
]

interface Stored {
  readonly character: CharacterStyle[]
  readonly paragraph: ParagraphStyle[]
}

const styles = persisted<Stored>(
  KEY,
  (v) => {
    const raw = v as Partial<Stored>
    return {
      character: Array.isArray(raw.character) ? raw.character.filter((s) => typeof s?.name === 'string').map((s) => ({ ...s, user: true })) : [],
      paragraph: Array.isArray(raw.paragraph) ? raw.paragraph.filter((s) => typeof s?.name === 'string').map((s) => ({ ...s, user: true })) : [],
    }
  },
  () => ({ character: [], paragraph: [] }),
  (next) => ({ character: next.character.map(({ user: _u, ...s }) => s), paragraph: next.paragraph.map(({ user: _u, ...s }) => s) }),
)

function read(): Stored {
  return styles.load()
}

function write(next: Stored): void {
  styles.save(next)
  store.set((s) => ({ textStylesVersion: s.textStylesVersion + 1 }))
}

export function characterStyles(): readonly CharacterStyle[] {
  return [...BUILTIN_CHARACTER, ...read().character]
}

export function paragraphStyles(): readonly ParagraphStyle[] {
  return [...BUILTIN_PARAGRAPH, ...read().paragraph]
}

function patchOf(style: CharacterStyle | ParagraphStyle): Partial<TextSpec> {
  const out: Record<string, unknown> = {}
  for (const [k, v] of Object.entries(style)) if (k !== 'name' && k !== 'user' && v !== undefined) out[k] = v
  return out as Partial<TextSpec>
}

function targetTextLayers(): string[] {
  const doc = store.doc
  if (!doc) return []
  const ids = doc.selectedIds.size ? [...doc.selectedIds] : doc.activeLayerId ? [doc.activeLayerId] : []
  return ids.filter((id) => doc.layers.find((n) => n.id === id)?.kind === 'text')
}

export function applyTextStyle(style: CharacterStyle | ParagraphStyle, kind: 'character' | 'paragraph'): boolean {
  const patch = patchOf(style)
  if (kind === 'paragraph' && store.state.textEdit && !store.state.textEdit.spec.box) delete (patch as { justify?: boolean }).justify
  if (store.state.textEdit) {
    styleText(patch)
    store.set({ activeTextStyle: { ...store.state.activeTextStyle, [kind]: style.name } })
    return true
  }
  const ids = targetTextLayers()
  if (ids.length === 0) {
    notify('refusal', 'Select a type layer to apply the style.')
    return false
  }
  const label = kind === 'character' ? 'Character Style' : 'Paragraph Style'
  for (const id of ids) restyleTextLayer(id, patch, label)
  store.set({ activeTextStyle: { ...store.state.activeTextStyle, [kind]: style.name } })
  return true
}

function currentSpec(): TextSpec | null {
  const edit = store.state.textEdit
  if (edit) return edit.spec
  const doc = store.doc
  const layer = doc?.activeLayer
  return layer?.kind === 'text' && layer.text ? layer.text : null
}

function uniqueName(base: string, taken: readonly { name: string }[]): string {
  const names = new Set(taken.map((s) => s.name))
  for (let i = 1; ; i++) if (!names.has(`${base} ${i}`)) return `${base} ${i}`
}

const BASE: ReadonlySet<string> = new Set(['font', 'size', 'color', 'tracking'])

function characterExtras(spec: TextSpec): Record<string, unknown> {
  const sel = store.state.textEdit?.sel
  const at = styleAt(spec, sel ? sel[0] : 0) as Record<string, unknown>
  const out: Record<string, unknown> = {}
  for (const k of RUN_KEYS) if (!BASE.has(k) && at[k] !== undefined) out[k] = at[k]
  return out
}

function paragraphFields(spec: TextSpec): TextParagraph {
  const out: Record<string, number> = {}
  for (const k of PARAGRAPH_KEYS) if (spec[k] !== undefined) out[k] = spec[k]!
  return out
}

export function newTextStyle(kind: 'character' | 'paragraph'): string | null {
  const spec = currentSpec()
  const stored = read()
  if (kind === 'character') {
    const name = uniqueName('Character Style', characterStyles())
    const style: CharacterStyle = spec ? { ...characterExtras(spec), name, font: spec.font, size: spec.size, leading: spec.leading, tracking: spec.tracking ?? 0, color: spec.color } : { name }
    write({ ...stored, character: [...stored.character, style] })
    return name
  }
  const name = uniqueName('Paragraph Style', paragraphStyles())
  const style: ParagraphStyle = spec ? { ...paragraphFields(spec), name, align: spec.align, justify: !!spec.justify } : { name }
  write({ ...stored, paragraph: [...stored.paragraph, style] })
  return name
}

export function deleteTextStyle(kind: 'character' | 'paragraph', name: string): void {
  const stored = read()
  write(kind === 'character' ? { ...stored, character: stored.character.filter((s) => s.name !== name) } : { ...stored, paragraph: stored.paragraph.filter((s) => s.name !== name) })
}
