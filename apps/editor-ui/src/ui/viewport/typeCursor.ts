const BEAM = 'M9 5h6M12 5v14M9 19h6'
const ON_PATH = 'M2 18c4-5 7 3 10-1s7-4 10 0'
const IN_PATH = 'M12 2a10 10 0 1 0 0.01 0'

function svg(mode: 'on' | 'in', vertical: boolean): string {
  const beam = vertical ? `<g transform="rotate(90 12 12)"><path d="${BEAM}"/></g>` : `<path d="${BEAM}"/>`
  const extra = mode === 'on' ? `<path d="${ON_PATH}" stroke-dasharray="2 2"/>` : `<path d="${IN_PATH}" stroke-dasharray="2 2"/>`
  const body = beam + extra
  return `<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" fill="none" stroke-linecap="round"><g stroke="#fff" stroke-width="3">${body}</g><g stroke="#000" stroke-width="1.2">${body}</g></svg>`
}

export function typePathCursor(mode: 'on' | 'in', vertical: boolean): string {
  return `url("data:image/svg+xml,${encodeURIComponent(svg(mode, vertical))}") 12 12, ${vertical ? 'vertical-text' : 'text'}`
}
