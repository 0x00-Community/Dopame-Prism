import { existsSync, mkdirSync, statSync, writeFileSync } from 'node:fs'
import { homedir } from 'node:os'
import { join } from 'node:path'
import { Acdev, CLI, RECOVER, ROOT, sleep, until as untilEvery } from './lib/acdev.ts'
import { ACTIVE_TAB_TITLE, ACTIVE_TOOL, centre, DIALOG_OPEN, LAYER_NAMES, largestCanvas, TAB_COUNT } from './lib/dom.ts'

const CORPUS = process.env.PSD_CORPUS ?? join(homedir(), '.cache', 'dopame', 'psd-tools-96eb134')

type Rect = readonly [number, number, number, number]

interface Step {
  readonly name: string
  readonly shot: string
  readonly canvas: Rect | null
  readonly title: string
  readonly layers: readonly string[]
  readonly status: string
  readonly note: string
  readonly ms: number
}

const args = process.argv.slice(2)
const session = args[args.indexOf('--session') + 1] ?? process.env.ACDEV_SESSION ?? ''
const out = args.includes('--out') ? args[args.indexOf('--out') + 1]! : join(ROOT, 'smoke-out')
if (!session || args.indexOf('--session') < 0) {
  console.error('usage: bun e2e/runtime-smoke.ts --session <acdev dev pid> [--out dir]')
  console.error('Needs a running acdev dev of this repo with no document open; ACDEV_CLI picks the CLI wrapper.')
  process.exit(2)
}
mkdirSync(out, { recursive: true })

const acdev = new Acdev(session)

const until = <T>(what: string, ms: number, probe: () => T | null | undefined | false): Promise<T> => untilEvery(what, ms, probe, 200)

const recoverShown = (): boolean =>
  acdev.page<boolean>(`[...document.querySelectorAll('[aria-modal="true"]')].some((e) => e.getAttribute('aria-label') === ${JSON.stringify(RECOVER)})`)

async function dismissRecover(): Promise<void> {
  for (let i = 0; i < 10 && recoverShown(); i++) {
    acdev.press('Escape')
    await sleep(500)
  }
  if (recoverShown()) throw new Error('the Recover Documents dialog stays up')
}

async function settle(): Promise<void> {
  const line = await until('the page to report journal.list ([recovery] line)', 60_000, () => {
    const lines = acdev.console().split('\n')
    const start = lines.findLastIndex((l) => l.includes('[editor] webgpu ') || l.includes('[editor] cpu display'))
    return start < 0 ? null : lines.slice(start).find((l) => l.includes('[recovery] '))
  })
  const offered = /\[recovery\] (\d+) journals offered/.exec(line)
  if (offered && Number(offered[1]) > 0) await until('the Recover Documents dialog', 15_000, recoverShown).catch(() => null)
  await dismissRecover()
  const open = acdev.modal()
  if (open !== null) throw new Error(`the "${open}" dialog is open; start from a page with no dialog`)
}

async function enter(): Promise<void> {
  await dismissRecover()
  acdev.press('Enter')
}

function centreOf(selector: string, text: string): [number, number] | null {
  return acdev.page<[number, number] | null>(`(() => {
    const want = ${JSON.stringify(text)}
    const all = [...document.querySelectorAll(${JSON.stringify(selector)})]
    const el = all.find((e) => (e.getAttribute('aria-label') ?? e.textContent ?? '').trim() === want)
      ?? all.find((e) => (e.textContent ?? '').trim().startsWith(want))
    if (!el) return null
    el.scrollIntoView({ block: 'nearest' })
    const r = el.getBoundingClientRect()
    if (r.width === 0) return null
    return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)]
  })()`)
}

async function clickText(selector: string, text: string): Promise<void> {
  const xy = await until(`"${text}" (${selector})`, 10_000, () => centreOf(selector, text))
  acdev.click(xy[0], xy[1])
  await sleep(350)
}

async function menu(...path: string[]): Promise<void> {
  await clickText('[role=menubar] [role=menuitem]', path[0]!)
  for (const item of path.slice(1, -1)) {
    const xy = await until(`submenu "${item}"`, 10_000, () => centreOf('[role=menu] [role=menuitem]', item))
    acdev.input([{ type: 'move', x: xy[0], y: xy[1] }])
    await sleep(400)
  }
  await clickText('[role=menu] [role=menuitem]', path[path.length - 1]!)
}

const activeTool = (): string => acdev.page<string>(ACTIVE_TOOL)

async function tool(label: string, key: string): Promise<void> {
  acdev.press(key.toLowerCase())
  await sleep(250)
  for (let i = 0; i < 6 && activeTool() !== label; i++) {
    acdev.press(key.toLowerCase(), 'Shift')
    await sleep(250)
  }
  if (activeTool() !== label) throw new Error(`cannot pick ${label} with ${key}: ${activeTool()}`)
}

const canvasRect = (): Rect | null =>
  acdev.page<Rect | null>(`(() => {
    const c = ${largestCanvas()}
    return c ? [Math.round(c.x), Math.round(c.y), Math.round(c.width), Math.round(c.height)] : null
  })()`)

const title = (): string => acdev.page<string>(ACTIVE_TAB_TITLE)
const tabs = (): number => acdev.page<number>(TAB_COUNT)
const layers = (): string[] => acdev.page<string[]>(LAYER_NAMES)
const status = (): string => acdev.page<string>(`([...document.querySelectorAll('[class*=status]')].pop()?.textContent ?? '').trim().slice(0, 160)`)

const steps: Step[] = []
let t0 = Date.now()

async function record(name: string, note = ''): Promise<void> {
  await sleep(900)
  const shot = join(out, `${String(steps.length + 1).padStart(2, '0')}-${name}.png`)
  acdev.shot(shot)
  const step: Step = { name, shot, canvas: canvasRect(), title: title(), layers: layers(), status: status(), note, ms: Date.now() - t0 }
  steps.push(step)
  console.log(JSON.stringify(step))
  t0 = Date.now()
}

function view(): Rect {
  const r = canvasRect()
  if (!r) throw new Error('no canvas')
  return r
}

async function openFile(file: string, base: string): Promise<void> {
  if (!existsSync(file)) throw new Error(`missing ${file}`)
  await dismissRecover()
  const before = tabs()
  acdev.choose('open', file)
  acdev.press('o', 'Meta')
  await until(`${base} to open`, 60_000, () => tabs() > before && title().startsWith(base))
  await sleep(800)
  for (let i = 0; i < 3 && acdev.page<boolean>(DIALOG_OPEN); i++) {
    acdev.press('Escape')
    await sleep(400)
  }
}

function docPoint(px: number, py: number, size: number): [number, number] {
  const [x, y, w, h] = view()
  return [Math.round(x + w / 2 - size / 2 + px), Math.round(y + h / 2 - size / 2 + py)]
}

async function run(): Promise<void> {
  await settle()
  if (tabs() !== 0) throw new Error(`${tabs()} documents are open; start from a fresh session`)

  await openFile(join(CORPUS, 'blend-and-clipping.psd'), 'blend-and-clipping')
  await record('psd-layers', 'blend-and-clipping.psd (512 x 512, 13 layers) at 100 %')

  acdev.press('n', 'Shift', 'Meta')
  await sleep(800)
  await tool('Brush Tool', 'B')
  const pts: [number, number][] = []
  for (let i = 0; i <= 60; i++) pts.push(docPoint(60 + i * 6.5, 330 + Math.sin((i / 60) * Math.PI * 4) * 40, 512))
  acdev.drag(pts)
  await record('brush-stroke', 'new layer, sine stroke with the default brush')

  await menu('Layer', 'Flatten Image')
  await sleep(1200)
  await tool('Quick Selection Tool', 'W')
  acdev.drag([docPoint(158, 158, 512), docPoint(170, 168, 512), docPoint(182, 178, 512), docPoint(188, 188, 512)])
  await sleep(2000)
  await record('quick-selection', 'flattened, one quick selection stroke inside the red square of "clipping"')

  acdev.press('r', 'Alt', 'Meta')
  await until('Select and Mask', 15_000, () => acdev.page<boolean>(DIALOG_OPEN))
  await sleep(2000)
  await record('select-and-mask', 'Select and Mask over the quick selection')
  acdev.press('Escape')
  await sleep(800)
  acdev.press('d', 'Meta')
  await sleep(400)

  await tool('Object Selection Tool', 'W')
  const a = docPoint(128, 384, 512)
  const b = docPoint(272, 511, 512)
  acdev.drag([a, [Math.round((a[0] + b[0]) / 2), Math.round((a[1] + b[1]) / 2)], b])
  await sleep(3000)
  await record('object-selection', 'rectangle mode box around the "none" square')
  acdev.press('d', 'Meta')

  await openFile(join(CORPUS, 'placedLayer.psd'), 'placedLayer')
  await record('smart-psd', 'placedLayer.psd: embedded-png is a smart object')
  await clickText('.layer-name', 'embedded-png')
  await menu('Layer', 'Smart Objects', 'Edit Contents')
  await until('the contents document', 30_000, () => title().startsWith('embedded-png'))
  await record('smart-contents', 'Layer > Smart Objects > Edit Contents')

  acdev.press('n', 'Meta')
  await until('the New dialog', 10_000, () => acdev.page<boolean>(DIALOG_OPEN))
  await sleep(500)
  const n = tabs()
  await enter()
  await until('the new document', 20_000, () => tabs() > n)
  acdev.press('0', 'Meta')
  await sleep(800)
  await tool('Horizontal Type Tool', 'T')
  const [x, y, w, h] = view()
  acdev.click(Math.round(x + w * 0.3), Math.round(y + h * 0.4))
  await sleep(800)
  acdev.input([{ type: 'text', text: 'Dopame 123' }])
  await sleep(800)
  await record('text-editing', 'Type tool, click, typed "Dopame 123"')
  const commit = acdev.page<[number, number] | null>(centre(`document.querySelector('button[title^="Commit current edits"]')`))
  if (!commit) throw new Error('no commit button for the text')
  acdev.click(commit[0], commit[1])
  await until('the text layer', 10_000, () => layers().some((name) => name.startsWith('Dopame')))
  await record('text-committed', 'the options bar commit button makes a text layer')

  const png = join(out, 'export.png')
  acdev.choose('save', png)
  await menu('File', 'Quick Export as PNG…')
  const size = await until('export.png', 30_000, () => (existsSync(png) && statSync(png).size > 0 ? statSync(png).size : null)).catch(() => 0)
  await record('export', `Quick Export as PNG: ${size} bytes`)
}

let failure: string | null = null
try {
  await run()
} catch (e) {
  failure = e instanceof Error ? e.message : String(e)
  try {
    await record('failure', failure)
  } catch {}
}
const errors = acdev.console('--level', 'errors').trim()
writeFileSync(join(out, 'steps.json'), JSON.stringify({ cli: CLI, session, failure, steps, errors }, null, 2))
console.log(failure ? `FAILED: ${failure}` : `ok: ${steps.length} steps, ${out}`)
process.exit(failure ? 1 : 0)
