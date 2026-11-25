import { useState } from 'react'
import { store, useApp } from '../../state/store.ts'
import { FONTS, parseFont } from '../../paint/text.ts'
import { Dropdown, Panel } from '../widgets/widgets.tsx'
import { notify } from '../../state/notify.ts'

const BLOCKS: readonly { id: string; label: string; from: number; to: number }[] = [
  { id: 'latin', label: 'Basic Latin', from: 0x21, to: 0x7e },
  { id: 'latin1', label: 'Latin-1 Supplement', from: 0xa1, to: 0xff },
  { id: 'latinA', label: 'Latin Extended-A', from: 0x100, to: 0x17f },
  { id: 'greek', label: 'Greek', from: 0x391, to: 0x3c9 },
  { id: 'cyrillic', label: 'Cyrillic', from: 0x410, to: 0x44f },
  { id: 'punct', label: 'General Punctuation', from: 0x2010, to: 0x205e },
  { id: 'currency', label: 'Currency Symbols', from: 0x20a0, to: 0x20c0 },
  { id: 'letterlike', label: 'Letterlike Symbols', from: 0x2100, to: 0x214f },
  { id: 'numbers', label: 'Number Forms', from: 0x2150, to: 0x2189 },
  { id: 'arrows', label: 'Arrows', from: 0x2190, to: 0x21ff },
  { id: 'math', label: 'Mathematical Operators', from: 0x2200, to: 0x22ff },
  { id: 'geometric', label: 'Geometric Shapes', from: 0x25a0, to: 0x25ff },
  { id: 'symbols', label: 'Miscellaneous Symbols', from: 0x2600, to: 0x26ff },
  { id: 'dingbats', label: 'Dingbats', from: 0x2701, to: 0x27bf },
  { id: 'cjk', label: 'CJK Symbols and Punctuation', from: 0x3001, to: 0x303f },
  { id: 'fullwidth', label: 'Fullwidth Forms', from: 0xff01, to: 0xff5e },
]

const RECENT_KEY = 'dopame.glyphs.recent'

function readRecent(): string[] {
  try {
    const list: unknown = JSON.parse(globalThis.localStorage?.getItem(RECENT_KEY) ?? '[]')
    return Array.isArray(list) ? list.filter((c): c is string => typeof c === 'string').slice(0, 12) : []
  } catch {
    return []
  }
}

function remember(ch: string): string[] {
  const next = [ch, ...readRecent().filter((c) => c !== ch)].slice(0, 12)
  try {
    globalThis.localStorage?.setItem(RECENT_KEY, JSON.stringify(next))
  } catch {
    return next
  }
  return next
}

function insertGlyph(ch: string): boolean {
  const el = document.querySelector<HTMLTextAreaElement>('textarea.text-input')
  if (!store.state.textEdit || !el) {
    notify('refusal', 'Click in a text layer with the Type tool to place the insertion point, then double-click a glyph.')
    return false
  }
  el.focus()
  el.setRangeText(ch, el.selectionStart ?? el.value.length, el.selectionEnd ?? el.value.length, 'end')
  el.dispatchEvent(new Event('input', { bubbles: true }))
  return true
}

const probe = typeof document !== 'undefined' ? document.createElement('canvas') : null
const shown = new Map<string, boolean>()
const notdef = new Map<string, string>()

function ink(font: string, ch: string): string {
  if (!probe) return ''
  probe.width = 24
  probe.height = 24
  const ctx = probe.getContext('2d', { willReadFrequently: true })
  if (!ctx) return ''
  ctx.clearRect(0, 0, 24, 24)
  ctx.font = `18px "${font}"`
  ctx.textBaseline = 'middle'
  ctx.fillText(ch, 2, 12)
  const d = ctx.getImageData(0, 0, 24, 24).data
  let h = 0
  for (let i = 3; i < d.length; i += 4) h = (h * 31 + d[i]!) | 0
  return `${h}`
}

function hasGlyph(font: string, ch: string): boolean {
  const key = `${font}|${ch}`
  const known = shown.get(key)
  if (known !== undefined) return known
  let box = notdef.get(font)
  if (box === undefined) {
    box = ink(font, '\uFFFF')
    notdef.set(font, box)
  }
  const mark = ink(font, ch)
  const ok = mark !== '' && mark !== box && mark !== '0'
  shown.set(key, ok)
  return ok
}

const codeOf = (ch: string) => `U+${ch.codePointAt(0)!.toString(16).toUpperCase().padStart(4, '0')}`

function GlyphsPage() {
  const edit = useApp((s) => s.textEdit)
  const typeFamily = useApp((s) => s.typeSettings.family)
  const editing = edit ? parseFont(edit.spec.font).family : typeFamily
  const [family, setFamily] = useState<string | null>(null)
  const font = family ?? editing
  const [block, setBlock] = useState('latin')
  const [large, setLarge] = useState(false)
  const [picked, setPicked] = useState<string | null>(null)
  const [recent, setRecent] = useState<string[]>(readRecent)
  const range = BLOCKS.find((b) => b.id === block) ?? BLOCKS[0]!
  const chars: string[] = []
  for (let c = range.from; c <= range.to; c++) {
    const ch = String.fromCodePoint(c)
    if (hasGlyph(font, ch)) chars.push(ch)
  }
  const cell = (ch: string, key: string) => (
    <button
      key={key}
      role="option"
      aria-selected={ch === picked}
      aria-label={`${codeOf(ch)} ${ch}`}
      title={`${codeOf(ch)} — double-click to insert`}
      className={ch === picked ? 'glyph-cell active' : 'glyph-cell'}
      style={{ fontFamily: `"${font}"` }}
      onPointerDown={(e) => e.preventDefault()}
      onClick={() => setPicked(ch)}
      onDoubleClick={() => {
        if (insertGlyph(ch)) setRecent(remember(ch))
      }}
    >
      {ch}
    </button>
  )
  return (
    <div className={large ? 'glyphs-page large' : 'glyphs-page'}>
      <div className="glyphs-bar">
        <Dropdown<string> value={font} options={[...new Set([font, ...FONTS])].map((f) => ({ id: f, label: f }))} width={150} onChange={setFamily} />
        <Dropdown<string> value={block} options={BLOCKS.map((b) => ({ id: b.id, label: b.label }))} width={170} onChange={setBlock} />
      </div>
      <div className="glyphs-recent" role="listbox" aria-label="Recently used glyphs">
        {recent.length ? recent.map((ch, i) => cell(ch, `r${i}`)) : <span className="muted">Recently used glyphs appear here</span>}
      </div>
      <div className="glyphs-grid" role="listbox" aria-label="Glyphs">
        {chars.map((ch) => cell(ch, ch))}
      </div>
      <footer className="panel-footer">
        <span className="muted">{picked ? `${codeOf(picked)}  ${picked}` : edit ? 'Double-click a glyph to insert it' : 'Edit a text layer to insert glyphs'}</span>
        <span className="grow" />
        <button title="Smaller glyphs" aria-label="Smaller glyphs" disabled={!large} onClick={() => setLarge(false)}>
          A
        </button>
        <button title="Larger glyphs" aria-label="Larger glyphs" disabled={large} onClick={() => setLarge(true)} className="glyphs-big">
          A
        </button>
      </footer>
    </div>
  )
}

export function GlyphsPanel() {
  return <Panel id="glyphs" tabs={['Glyphs']} pages={[<GlyphsPage key="g" />]} />
}
