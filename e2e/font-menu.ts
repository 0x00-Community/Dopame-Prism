import { mkdirSync } from 'node:fs'
import { join } from 'node:path'
import { Acdev, ROOT, sleep } from './lib/acdev.ts'
import { centre, DIALOG_OPEN } from './lib/dom.ts'
import { EditorUi } from './lib/ui.ts'

const args = process.argv.slice(2)
const session = args[args.indexOf('--session') + 1] ?? process.env.ACDEV_SESSION ?? ''
const out = args.includes('--out') ? args[args.indexOf('--out') + 1]! : join(ROOT, 'font-menu-out')
const family = args.includes('--family') ? args[args.indexOf('--family') + 1]! : 'Avenir Next'
const style = args.includes('--style') ? args[args.indexOf('--style') + 1]! : 'Demi Bold'
if (!session || args.indexOf('--session') < 0) {
  console.error('usage: bun e2e/font-menu.ts --session <acdev dev pid> [--out dir] [--family "Avenir Next"] [--style "Demi Bold"]')
  console.error('Needs a running bun run dev:e2e of this repo (screen pinned to 1280 x 800) with no document open; ACDEV_CLI picks the CLI wrapper.')
  process.exit(2)
}
mkdirSync(out, { recursive: true })

const acdev = new Acdev(session)
const ui = new EditorUi(acdev)
const until = ui.until.bind(ui)
const FAMILY_INPUT = `document.querySelector('.options-bar input[aria-label="Font family"]')`
const STYLE_FIELD = `document.querySelector('.options-bar [role="combobox"][aria-label="Font style"]')`
const ROWS = `[...document.querySelectorAll('.font-menu .font-row .font-name')].map((e) => e.textContent)`
const ACTIVE_ROW = `document.querySelector('.font-menu .font-row.active .font-name')?.textContent ?? null`
let shots = 0

function check(ok: boolean, what: string): void {
  if (!ok) throw new Error(`failed: ${what}`)
  console.log(`ok: ${what}`)
}

async function shot(name: string): Promise<void> {
  await sleep(700)
  const file = join(out, `${String(++shots).padStart(2, '0')}-${name}.png`)
  acdev.shot(file)
  console.log(`shot: ${file}`)
}

const rows = (): string[] => acdev.page<string[]>(ROWS)
const familyValue = (): string => acdev.page<string>(`${FAMILY_INPUT}?.value ?? ''`)
const styleValue = (): string => acdev.page<string>(`${STYLE_FIELD}?.querySelector('span')?.textContent?.trim() ?? ''`)

acdev.requireScreen()
await ui.settle()
acdev.press('n', 'Meta')
await until('the New dialog', 10_000, () => acdev.page<boolean>(DIALOG_OPEN))
await sleep(500)
const tabs = ui.tabs()
await ui.enter()
await until('the new document', 20_000, () => ui.tabs() > tabs)
acdev.press('0', 'Meta')
await sleep(800)
await ui.tool('Horizontal Type Tool', 'T')

const input = await until('the font family field', 10_000, () => acdev.page<[number, number] | null>(centre(FAMILY_INPUT)))
acdev.click(input[0], input[1])
await until('the font menu', 10_000, () => rows().length > 0)
const fontsLine = await until('the [fonts] console line', 10_000, () =>
  acdev
    .console()
    .split('\n')
    .findLast((l) => l.includes('[fonts] ')),
)
console.log(fontsLine.trim())
check(/\[fonts\] \d+ families/.test(fontsLine), 'the worker listed the installed fonts')
await shot('menu-open')

acdev.input([{ type: 'text', text: family.slice(0, 4).toLowerCase() }])
await until('the filtered list', 10_000, () => rows()[0]?.toLowerCase().startsWith(family.slice(0, 4).toLowerCase()))
const filtered = rows()
check(filtered.includes(family), `searching "${family.slice(0, 4).toLowerCase()}" lists ${family} (${filtered.length} rows: ${filtered.slice(0, 6).join(', ')})`)
await shot('menu-search')

const target = filtered.indexOf(family)
for (let i = 0; i < target; i++) acdev.press('ArrowDown')
await until(`${family} highlighted`, 5_000, () => acdev.page<string | null>(ACTIVE_ROW) === family)
check(true, `arrow keys move the highlight to ${family}`)
acdev.press('Enter')
await until('the menu to close', 5_000, () => rows().length === 0)
await until(`the family field to show ${family}`, 5_000, () => familyValue() === family)
check(true, `Enter picks ${family}`)

const styleAt = await until('the style field', 5_000, () => acdev.page<[number, number] | null>(centre(STYLE_FIELD)))
acdev.click(styleAt[0], styleAt[1])
const styles = await until('the style list', 5_000, () => {
  const s = acdev.page<string[]>(`[...document.querySelectorAll('.dropdown-list [role="option"]')].map((e) => e.textContent.trim())`)
  return s.length > 0 ? s : null
})
check(styles.includes(style), `${family} offers ${styles.length} styles: ${styles.join(', ')}`)
await shot('style-list')
await ui.clickText('.dropdown-list [role="option"]', style)
await until(`the style field to show ${style}`, 15_000, () => styleValue() === style).catch((e: Error) => {
  throw new Error(`${e.message}; it shows ${JSON.stringify(styleValue())}`)
})
check(true, `${style} picked`)

const [x, y, w, h] = ui.view()
acdev.click(Math.round(x + w * 0.2), Math.round(y + h * 0.45))
await sleep(800)
acdev.input([{ type: 'text', text: `${family} ${style}` }])
await sleep(1200)
await shot('typed')
const commit = acdev.page<[number, number] | null>(centre(`document.querySelector('button[title^="Commit current edits"]')`))
if (!commit) throw new Error('no commit button for the text')
acdev.click(commit[0], commit[1])
await until('the text layer', 10_000, () => ui.layers().some((name) => name.startsWith(family)))
await until('the options bar to show the layer font', 5_000, () => familyValue() === family && styleValue() === style)
check(true, `the committed layer uses ${family} ${style}`)
await shot('committed')

acdev.click(input[0], input[1])
await until('the font menu', 10_000, () => rows().length > 0)
acdev.input([{ type: 'text', text: 'zzzz' }])
await until('the empty result', 5_000, () => acdev.page<boolean>(`!!document.querySelector('.font-menu .font-empty')`))
check(true, 'a search without matches says so')
acdev.press('Escape')
await until('the menu to close', 5_000, () => rows().length === 0)
check(familyValue() === family, 'Escape closes the menu and keeps the family')
console.log(`ok: ${shots} screenshots in ${out}`)
