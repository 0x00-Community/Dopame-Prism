import { existsSync, mkdirSync, statSync, writeFileSync } from 'node:fs'
import { homedir } from 'node:os'
import { join } from 'node:path'
import { Acdev, CLI, ROOT, type Screen, sleep } from './lib/acdev.ts'
import { centre, DIALOG_OPEN } from './lib/dom.ts'
import { EditorUi, type Rect } from './lib/ui.ts'

const CORPUS = process.env.PSD_CORPUS ?? join(homedir(), '.cache', 'dopame', 'psd-tools-96eb134')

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
  console.error('Needs a running bun run dev:e2e of this repo (screen pinned to 1280 x 800) with no document open; ACDEV_CLI picks the CLI wrapper.')
  process.exit(2)
}
mkdirSync(out, { recursive: true })

const acdev = new Acdev(session)

const ui = new EditorUi(acdev)
const until = ui.until.bind(ui)

const steps: Step[] = []
let screen: Screen | null = null
let t0 = Date.now()

async function record(name: string, note = ''): Promise<void> {
  await sleep(900)
  const shot = join(out, `${String(steps.length + 1).padStart(2, '0')}-${name}.png`)
  acdev.shot(shot)
  const step: Step = { name, shot, canvas: ui.canvasRect(), title: ui.title(), layers: ui.layers(), status: ui.status(), note, ms: Date.now() - t0 }
  steps.push(step)
  console.log(JSON.stringify(step))
  t0 = Date.now()
}

async function openFile(file: string, base: string): Promise<void> {
  if (!existsSync(file)) throw new Error(`missing ${file}`)
  await ui.dismissRecover()
  const before = ui.tabs()
  acdev.choose('open', file)
  acdev.press('o', 'Meta')
  await until(`${base} to open`, 60_000, () => ui.tabs() > before && ui.title().startsWith(base))
  await sleep(800)
  for (let i = 0; i < 3 && acdev.page<boolean>(DIALOG_OPEN); i++) {
    acdev.press('Escape')
    await sleep(400)
  }
}

function docPoint(px: number, py: number, size: number): [number, number] {
  const [x, y, w, h] = ui.view()
  return [Math.round(x + w / 2 - size / 2 + px), Math.round(y + h / 2 - size / 2 + py)]
}

async function run(): Promise<void> {
  screen = acdev.requireScreen()
  await ui.settle()
  if (ui.tabs() !== 0) throw new Error(`${ui.tabs()} documents are open; start from a fresh session`)

  await openFile(join(CORPUS, 'blend-and-clipping.psd'), 'blend-and-clipping')
  await record('psd-layers', 'blend-and-clipping.psd (512 x 512, 13 layers) at 100 %')

  acdev.press('n', 'Shift', 'Meta')
  await sleep(800)
  await ui.tool('Brush Tool', 'B')
  const pts: [number, number][] = []
  for (let i = 0; i <= 60; i++) pts.push(docPoint(60 + i * 6.5, 330 + Math.sin((i / 60) * Math.PI * 4) * 40, 512))
  acdev.drag(pts)
  await record('brush-stroke', 'new layer, sine stroke with the default brush')

  await ui.menu('Layer', 'Flatten Image')
  await sleep(1200)
  await ui.tool('Quick Selection Tool', 'W')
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

  await ui.tool('Object Selection Tool', 'W')
  const a = docPoint(128, 384, 512)
  const b = docPoint(272, 511, 512)
  acdev.drag([a, [Math.round((a[0] + b[0]) / 2), Math.round((a[1] + b[1]) / 2)], b])
  await sleep(3000)
  await record('object-selection', 'rectangle mode box around the "none" square')
  acdev.press('d', 'Meta')

  await openFile(join(CORPUS, 'placedLayer.psd'), 'placedLayer')
  await record('smart-psd', 'placedLayer.psd: embedded-png is a smart object')
  await ui.clickText('.layer-name', 'embedded-png')
  await ui.menu('Layer', 'Smart Objects', 'Edit Contents')
  await until('the contents document', 30_000, () => ui.title().startsWith('embedded-png'))
  await record('smart-contents', 'Layer > Smart Objects > Edit Contents')

  acdev.press('n', 'Meta')
  await until('the New dialog', 10_000, () => acdev.page<boolean>(DIALOG_OPEN))
  await sleep(500)
  const n = ui.tabs()
  await ui.enter()
  await until('the new document', 20_000, () => ui.tabs() > n)
  acdev.press('0', 'Meta')
  await sleep(800)
  await ui.tool('Horizontal Type Tool', 'T')
  const [x, y, w, h] = ui.view()
  acdev.click(Math.round(x + w * 0.3), Math.round(y + h * 0.4))
  await sleep(800)
  acdev.input([{ type: 'text', text: 'Dopame 123' }])
  await sleep(800)
  await record('text-editing', 'Type tool, click, typed "Dopame 123"')
  const commit = acdev.page<[number, number] | null>(centre(`document.querySelector('button[title^="Commit current edits"]')`))
  if (!commit) throw new Error('no commit button for the text')
  acdev.click(commit[0], commit[1])
  await until('the text layer', 10_000, () => ui.layers().some((name) => name.startsWith('Dopame')))
  await record('text-committed', 'the options bar commit button makes a text layer')

  const png = join(out, 'export.png')
  acdev.choose('save', png)
  await ui.menu('File', 'Quick Export as PNG…')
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
writeFileSync(join(out, 'steps.json'), JSON.stringify({ cli: CLI, session, screen, failure, steps, errors }, null, 2))
console.log(failure ? `FAILED: ${failure}` : `ok: ${steps.length} steps, ${out}`)
process.exit(failure ? 1 : 0)
