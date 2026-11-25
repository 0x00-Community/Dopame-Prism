export interface Combo {
  readonly meta: boolean
  readonly ctrl: boolean
  readonly alt: boolean
  readonly shift: boolean
  readonly code: string
}

const KEY_CODES: Readonly<Record<string, string>> = {
  '[': 'BracketLeft',
  ']': 'BracketRight',
  ';': 'Semicolon',
  ',': 'Comma',
  "'": 'Quote',
  '+': 'Equal',
  '=': 'Equal',
  '−': 'Minus',
  '-': 'Minus',
  '⌫': 'Backspace',
  '/': 'Slash',
  '.': 'Period',
  '\\': 'Backslash',
  '`': 'Backquote',
}

const CODE_KEYS: Readonly<Record<string, string>> = {
  BracketLeft: '[',
  BracketRight: ']',
  Semicolon: ';',
  Comma: ',',
  Quote: "'",
  Equal: '+',
  Minus: '−',
  Backspace: '⌫',
  Slash: '/',
  Period: '.',
  Backslash: '\\',
  Backquote: '`',
}

export function parseKeys(keys: string): Combo | null {
  let rest = keys
  const take = (glyph: string) => {
    const has = rest.includes(glyph)
    rest = rest.replace(glyph, '')
    return has
  }
  const ctrl = take('⌃')
  const alt = take('⌥')
  const shift = take('⇧')
  const meta = take('⌘')
  if (!rest) return null
  let code = KEY_CODES[rest]
  if (!code && /^[A-Z]$/i.test(rest)) code = `Key${rest.toUpperCase()}`
  if (!code && /^[0-9]$/.test(rest)) code = `Digit${rest}`
  if (!code && /^F([1-9]|1[0-2])$/.test(rest)) code = rest
  return code ? { meta, ctrl, alt, shift, code } : null
}

export function comboMatches(c: Combo, e: { metaKey: boolean; ctrlKey: boolean; altKey: boolean; shiftKey: boolean; code: string }): boolean {
  if (c.code !== e.code || c.meta !== e.metaKey || c.ctrl !== e.ctrlKey || c.alt !== e.altKey) return false
  return c.code === 'Equal' && !c.shift ? true : c.shift === e.shiftKey
}

export function formatCombo(e: { metaKey: boolean; ctrlKey: boolean; altKey: boolean; shiftKey: boolean; code: string }): string | null {
  let key: string | undefined = CODE_KEYS[e.code]
  if (!key && /^Key[A-Z]$/.test(e.code)) key = e.code.slice(3)
  if (!key && /^Digit[0-9]$/.test(e.code)) key = e.code.slice(5)
  if (!key && /^F([1-9]|1[0-2])$/.test(e.code)) key = e.code
  if (!key) return null
  return `${e.ctrlKey ? '⌃' : ''}${e.altKey ? '⌥' : ''}${e.shiftKey ? '⇧' : ''}${e.metaKey ? '⌘' : ''}${key}`
}

export function needsModifier(c: Combo): boolean {
  return !c.meta && !c.ctrl && !c.alt && !/^F([1-9]|1[0-2])$/.test(c.code)
}

const STORE_KEY = 'dopame.shortcuts'

export function loadShortcutOverrides(): Record<string, string> {
  try {
    const v: unknown = JSON.parse(globalThis.localStorage?.getItem(STORE_KEY) ?? '{}')
    if (!v || typeof v !== 'object' || Array.isArray(v)) return {}
    return Object.fromEntries(Object.entries(v).filter((e): e is [string, string] => typeof e[1] === 'string'))
  } catch {
    return {}
  }
}

export function saveShortcutOverrides(overrides: Readonly<Record<string, string>>): void {
  try {
    globalThis.localStorage?.setItem(STORE_KEY, JSON.stringify(overrides))
  } catch {
    return
  }
}
