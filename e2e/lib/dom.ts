export const ACTIVE_TAB_TITLE = `document.querySelector('.doc-tab.active .doc-tab-title')?.textContent ?? ''`
export const TAB_COUNT = `document.querySelectorAll('.doc-tab').length`
export const TAB_COUNT_WITH_HIDDEN = `document.querySelectorAll('.doc-tab').length + (parseInt(document.querySelector('.doc-tabs-more')?.getAttribute('title') ?? '0', 10) || 0)`
export const TAB_TEXTS = `[...document.querySelectorAll('.doc-tab')].map((t) => t.textContent ?? '')`
export const ANY_TAB_DIRTY = `[...document.querySelectorAll('.doc-tab')].some((t) => /\\*/.test(t.textContent ?? ''))`
export const LAYER_ROWS = `.layers-list .layer-row[data-id]`
export const LAYER_COUNT = `document.querySelectorAll(${JSON.stringify(LAYER_ROWS)}).length`
export const LAYER_NAMES = `[...document.querySelectorAll('.layer-name')].map((e) => e.textContent.trim()).slice(0, 12)`
export const DIALOG_OPEN = `!!document.querySelector('[role=dialog]')`
export const ACTIVE_TOOL = `document.querySelector('button.tool.active')?.getAttribute('aria-label') ?? ''`

export function centre(element: string): string {
  return `(() => { const t = ${element}; if (!t) return null; const r = t.getBoundingClientRect(); return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)] })()`
}

export function largestCanvas(): string {
  return `[...document.querySelectorAll('canvas')].map((e) => e.getBoundingClientRect()).sort((a, b) => b.width * b.height - a.width * a.height)[0]`
}
