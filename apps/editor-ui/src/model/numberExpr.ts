const UNIT_TAIL = /[\p{L}%°‰\s]+$/u
const TOKEN = /\s*(\d+(?:\.\d*)?|\.\d+|[-+*/()])/y

export function evaluateNumber(text: string): number | null {
  const src = text.replace(/,/g, '.').trim().replace(UNIT_TAIL, '')
  if (!src) return null
  const tokens: string[] = []
  TOKEN.lastIndex = 0
  while (TOKEN.lastIndex < src.length) {
    const at = TOKEN.lastIndex
    const m = TOKEN.exec(src)
    if (!m || m.index !== at) return null
    tokens.push(m[1]!)
  }
  let i = 0
  const peek = () => tokens[i]
  const expr = (): number => {
    let v = term()
    while (peek() === '+' || peek() === '-') v = tokens[i++] === '+' ? v + term() : v - term()
    return v
  }
  const term = (): number => {
    let v = factor()
    while (peek() === '*' || peek() === '/') v = tokens[i++] === '*' ? v * factor() : v / factor()
    return v
  }
  const factor = (): number => {
    const t = tokens[i++]
    if (t === '-') return -factor()
    if (t === '+') return factor()
    if (t === '(') {
      const v = expr()
      return tokens[i++] === ')' ? v : Number.NaN
    }
    return t !== undefined && /[\d.]/.test(t) ? Number(t) : Number.NaN
  }
  const v = expr()
  return i === tokens.length && Number.isFinite(v) ? v : null
}

export function stepDecimals(step: number): number {
  const s = String(step)
  const dot = s.indexOf('.')
  return dot < 0 ? 0 : s.length - dot - 1
}

export function formatNumber(v: number, step: number): string {
  return v.toFixed(stepDecimals(step))
}

export function joinUnit(text: string, unit: string | undefined): string {
  if (!unit) return text
  return /^[%°‰]/.test(unit) ? `${text}${unit}` : `${text} ${unit}`
}
