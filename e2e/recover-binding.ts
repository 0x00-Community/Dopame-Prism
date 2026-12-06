import { execSync } from 'node:child_process'
import { createHash } from 'node:crypto'
import { copyFileSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { basename, join } from 'node:path'
import { encodePng } from '../tools/lib/png.ts'
import { Acdev, RECOVER, ROOT, sleep, until, WEB } from './lib/acdev.ts'
import { ACTIVE_TAB_TITLE, ANY_TAB_DIRTY, LAYER_COUNT, TAB_TEXTS } from './lib/dom.ts'

const LINKED = join(ROOT, 'native', 'tests', 'fixtures', 'psd-tools-placedLayer.psd')
const PRECHECK = 'Before saving '

function usage(): never {
  console.error('usage: bun e2e/recover-binding.ts --session <acdev dev pid> --dir <scratch folder>')
  console.error('Opens a PSD and a PNG, edits them, kills the editor worker, duplicates a layer so the page notices,')
  console.error('and checks that each recovered document keeps its file:')
  console.error('the tab title, the dirty marker, ⌘S in place with the save precheck (PSD) and the Save As suggestion (PNG).')
  process.exit(2)
}

let session = process.env.ACDEV_SESSION ?? ''
let dir = ''
for (let i = 2; i < process.argv.length; i++) {
  const a = process.argv[i]
  if (a === '--session') session = process.argv[++i] ?? ''
  else if (a === '--dir') dir = process.argv[++i] ?? ''
  else usage()
}
if (!session || !dir) usage()

const acdev = new Acdev(session)
const shots = join(dir, 'shots')
mkdirSync(shots, { recursive: true })

const tabs = (): string[] => acdev.page<string[]>(TAB_TEXTS)
const title = (): string => acdev.page<string>(ACTIVE_TAB_TITLE)
const layerCount = (): number => acdev.page<number>(LAYER_COUNT)
const dirty = (): boolean => acdev.page<boolean>(ANY_TAB_DIRTY)
const sha = (file: string): string => createHash('sha256').update(readFileSync(file)).digest('hex')
const lines = (from: number, prefix: string): string[] =>
  acdev
    .consoleLines(from + 1)
    .map((l) => l.text)
    .filter((t) => t.startsWith(prefix))

const results: { name: string; ok: boolean }[] = []

function check(name: string, ok: boolean, detail: string): void {
  results.push({ name, ok })
  console.log(`${ok ? 'PASS' : 'FAIL'} ${name}: ${detail}`)
}

async function clearDialogs(): Promise<void> {
  for (let i = 0; i < 10; i++) {
    const open = acdev.modal()
    if (open === null) return
    if (open !== RECOVER && !open.endsWith('Compatibility')) throw new Error(`the "${open}" dialog is open`)
    acdev.press('Escape')
    await sleep(400)
  }
}

async function open(file: string): Promise<void> {
  const n = tabs().length
  acdev.choose('open', file)
  acdev.press('o', 'Meta')
  await until(`${file} to open`, 60_000, () => (tabs().length === n + 1 ? true : null))
  await sleep(500)
  await clearDialogs()
}

async function edit(): Promise<void> {
  const n = layerCount()
  acdev.press('j', 'Meta')
  await until('the duplicated layer', 15_000, () => (layerCount() === n + 1 && dirty() ? true : null))
}

function workerPid(): string {
  const pattern = `[e]ditor-worker --data-dir .*${WEB.replace(/[^A-Za-z0-9_-]/g, '.')}`
  const pids = execSync(`pgrep -f '${pattern}' || true`).toString().trim().split('\n').filter(Boolean)
  if (pids.length !== 1) throw new Error(`expected one editor worker for ${WEB}, found ${pids.length}`)
  return pids[0]!
}

async function killWorker(what: string, docs: number): Promise<string[]> {
  const from = acdev.lastSeq()
  const pid = workerPid()
  execSync(`kill -9 ${pid}`)
  await sleep(500)
  acdev.press('j', 'Meta')
  const done = await until(`${what}: the documents to be recovered`, 60_000, () => {
    const got = lines(from, '[recovery] ').filter((t) => t.includes(' -> '))
    return got.length >= docs ? got : null
  })
  await sleep(1500)
  return done
}

function queueWrite(): string | null {
  for (const answer of [['write'], ['button', '0']]) {
    try {
      acdev.choose(...answer)
      return answer.join(' ')
    } catch {
      continue
    }
  }
  return null
}

async function psdFlow(): Promise<void> {
  const file = join(dir, 'recover.psd')
  copyFileSync(LINKED, file)
  await open(file)
  await edit()
  const before = title()
  const hash0 = sha(file)
  acdev.shot(join(shots, 'psd-1-edited.png'))
  const recovered = await killWorker('PSD', 1)
  acdev.shot(join(shots, 'psd-2-recovered.png'))
  const after = title()
  check(
    'the recovered PSD keeps its file name in the tab title and its dirty marker',
    after === before && after.startsWith('recover.psd') && dirty(),
    `before “${before}”, after “${after}”; ${recovered.join(' | ')}`,
  )
  check('recovery reports the bound file and the carried dirty state', recovered.some((l) => l.endsWith('file recover.psd modified true')), recovered.join(' | '))

  const from = acdev.lastSeq()
  const permission = queueWrite()
  if (!permission) acdev.choose('save', file)
  acdev.press('s', 'Meta')
  const asked = await until('⌘S on the recovered PSD: the save precheck', 60_000, () => {
    const m = acdev.modal()
    return m?.startsWith(PRECHECK) ? m : null
  })
  acdev.shot(join(shots, 'psd-3-precheck.png'))
  const prechecks = lines(from, '[save] precheck ')
  acdev.press('Enter')
  await until('the dirty marker to clear after Replace', 60_000, () => (dirty() ? null : true))
  await sleep(800)
  acdev.shot(join(shots, 'psd-4-saved.png'))
  const writes = lines(from, '[save] write ')
  check(
    '⌘S on the recovered PSD goes in place to the opened file, through the precheck, and writes once',
    lines(from, '[save] in place recover.psd').length === 1 &&
      prechecks.length === 1 &&
      /: 2 from opening/.test(prechecks[0] ?? '') &&
      writes.length === 1 &&
      writes[0] === `[save] write recover.psd ${sha(file)}` &&
      sha(file) !== hash0,
    `${asked}; ${prechecks.join(' | ')}; ${writes.join(' | ') || 'no write'}`,
  )
}

function png(w: number, h: number): Buffer {
  const rgb = new Uint8Array(w * h * 3)
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) rgb.set([x * 4, y * 4, 160], (y * w + x) * 3)
  return encodePng(rgb, w, h, 3)
}

async function pngFlow(): Promise<void> {
  const file = join(dir, 'pattern.png')
  writeFileSync(file, png(64, 48))
  await open(file)
  await edit()
  const before = title()
  const recovered = await killWorker('PNG', 2)
  acdev.shot(join(shots, 'png-1-recovered.png'))
  const after = title()
  check('the recovered PNG keeps “pattern.png” in the tab title and its dirty marker', after === before && after.startsWith('pattern.png') && dirty(), `before “${before}”, after “${after}”`)
  check('both open documents were recovered', recovered.length >= 2, recovered.join(' | '))

  const from = acdev.lastSeq()
  const out = join(dir, 'pattern.psd')
  acdev.choose('save', out)
  acdev.press('s', 'Meta')
  await until('pattern.psd to be written', 30_000, () => (existsSync(out) && lines(from, '[save] write ').length > 0 ? true : null))
  await sleep(800)
  const asks = lines(from, '[save] ask ')
  check(
    '⌘S on the recovered PNG asks for a PSD named after the opened file and says why',
    asks.length === 1 && asks[0]!.startsWith('[save] ask pattern.psd: pattern.png is a PNG file') && lines(from, `[save] write ${basename(out)} `).length === 1,
    asks.join(' | ') || 'no [save] ask line',
  )
}

await clearDialogs()
await psdFlow()
await pngFlow()
const failed = results.filter((r) => !r.ok)
console.log(`${results.length - failed.length}/${results.length} checks passed`)
process.exit(failed.length === 0 ? 0 : 1)
