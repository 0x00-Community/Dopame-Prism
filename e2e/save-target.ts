import { copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs'
import { homedir } from 'node:os'
import { join } from 'node:path'
import { encodePng } from '../tools/lib/png.ts'
import { Acdev, RECOVER, ROOT, sleep, until } from './lib/acdev.ts'
import { ACTIVE_TAB_TITLE, ANY_TAB_DIRTY, LAYER_COUNT, TAB_TEXTS } from './lib/dom.ts'

const FIXTURE = join(ROOT, 'native', 'tests', 'fixtures', 'psd-tools-type-layer.psd')

function usage(): never {
  console.error('usage: bun e2e/save-target.ts --session <acdev dev pid> --dir <scratch folder> [--dev-log <acdev dev output>]')
  console.error('Drives File ▸ Open, ⌘S and Save As through `acdev choose` in a running acdev dev of this repo and checks where the bytes land.')
  console.error('Runtimes that ask for write permission on an opened file (`acdev choose write`) are checked on that path, others on the picker path.')
  process.exit(2)
}

let session = process.env.ACDEV_SESSION ?? ''
let dir = ''
let devLog = process.env.ACDEV_DEV_LOG ?? ''
for (let i = 2; i < process.argv.length; i++) {
  const a = process.argv[i]
  if (a === '--session') session = process.argv[++i] ?? ''
  else if (a === '--dir') dir = process.argv[++i] ?? ''
  else if (a === '--dev-log') devLog = process.argv[++i] ?? ''
  else usage()
}
if (!session || !dir) usage()

const acdev = new Acdev(session)

const tabs = (): string[] => acdev.page<string[]>(TAB_TEXTS)
const title = (): string => acdev.page<string>(ACTIVE_TAB_TITLE)
const layerCount = (): number => acdev.page<number>(LAYER_COUNT)
const dirty = (): boolean => acdev.page<boolean>(ANY_TAB_DIRTY)

async function clearRecover(): Promise<void> {
  for (let i = 0; i < 10; i++) {
    const open = acdev.modal()
    if (open === null) return
    if (open !== RECOVER) throw new Error(`the "${open}" dialog is open; this check needs a page with no dialog`)
    acdev.press('Escape')
    await sleep(400)
  }
}

async function saveLine(from: number): Promise<string> {
  const line = await until('a [save] line', 20_000, () => acdev.consoleLines(from + 1).find((l) => l.text.startsWith('[save] ')) ?? null)
  return line.text
}

async function clean(what: string): Promise<void> {
  await until(`${what}: the dirty marker to clear`, 60_000, () => (dirty() ? null : true))
  await sleep(500)
  if (acdev.modal() === 'PSD Compatibility') {
    acdev.press('Escape')
    await until('the PSD Compatibility report to close', 10_000, () => (acdev.modal() === null ? true : null))
  }
}

async function edit(): Promise<void> {
  const n = layerCount()
  acdev.press('j', 'Meta')
  await until('the duplicated layer', 15_000, () => (layerCount() === n + 1 && dirty() ? true : null))
}

async function open(file: string): Promise<void> {
  const n = tabs().length
  acdev.choose('open', file)
  acdev.press('o', 'Meta')
  await until(`${file} to open`, 60_000, () => (tabs().length === n + 1 ? true : null))
  await sleep(500)
}

async function close(): Promise<void> {
  const n = tabs().length
  acdev.press('w', 'Meta')
  await until('the document to close without asking', 15_000, () => (tabs().length === n - 1 ? true : acdev.modal() ? (() => { throw new Error(`closing asked: ${acdev.modal()}`) })() : null))
}

function queueWrite(): { readonly answer: string | null; readonly refused: string[] } {
  const refused: string[] = []
  for (const answer of [['write'], ['button', '0']]) {
    try {
      acdev.choose(...answer)
      return { answer: answer.join(' '), refused }
    } catch (error) {
      refused.push(`\`acdev choose ${answer.join(' ')}\` refused: ${(error as Error).message.split('\n')[0]}`)
    }
  }
  return { answer: null, refused }
}

function stamp(file: string): string {
  const s = statSync(file)
  return `${s.size}:${s.mtimeMs}`
}

function png(w: number, h: number): Buffer {
  const rgb = new Uint8Array(w * h * 3)
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) rgb.set([x * 4, y * 4, 160], (y * w + x) * 3)
  return encodePng(rgb, w, h, 3)
}

const results: { name: string; ok: boolean; detail: string }[] = []

function check(name: string, ok: boolean, detail: string): void {
  results.push({ name, ok, detail })
  console.log(`${ok ? 'PASS' : 'FAIL'} ${name}: ${detail}`)
}

function documentsList(): string[] {
  const docs = join(homedir(), 'Documents')
  return existsSync(docs) ? readdirSync(docs).sort() : []
}

async function main(): Promise<void> {
  mkdirSync(dir, { recursive: true })
  const run = join(dir, `run-${Date.now()}`)
  mkdirSync(run)
  const psd = join(run, 'opened.psd')
  const pngFile = join(run, 'flat.png')
  copyFileSync(FIXTURE, psd)
  writeFileSync(pngFile, png(64, 48))
  const documentsBefore = documentsList()
  await clearRecover()

  await open(psd)
  const layers0 = layerCount()
  await edit()
  let from = acdev.lastSeq()
  let before = stamp(psd)
  const inode0 = statSync(psd).ino
  const queued = queueWrite()
  const permission = queued.answer !== null
  console.log(permission ? `path: the runtime asks for write permission (queued \`acdev choose ${queued.answer}\`)` : `path: picker (${queued.refused.join('; ')})`)
  if (!permission) acdev.choose('save', psd)
  acdev.press('s', 'Meta')
  let line = await saveLine(from)
  await clean('first ⌘S on the opened PSD')
  const firstDetail = `${line} (opened.psd ${before} → ${stamp(psd)}, inode ${inode0} → ${statSync(psd).ino})`
  if (permission) check('first ⌘S on an opened PSD writes in place after the write permission', line === '[save] in place opened.psd' && stamp(psd) !== before, firstDetail)
  else check('first ⌘S on an opened read-only PSD asks and the picker targets that file', line.startsWith('[save] ask opened.psd') && stamp(psd) !== before, firstDetail)

  await edit()
  from = acdev.lastSeq()
  before = stamp(psd)
  acdev.press('s', 'Meta')
  line = await saveLine(from)
  await clean('second ⌘S')
  check('second ⌘S writes in place without a picker', line === '[save] in place opened.psd' && stamp(psd) !== before, `${line} (opened.psd ${before} → ${stamp(psd)})`)

  await close()
  await open(psd)
  check('reopened PSD has both edits', layerCount() === layers0 + 2, `${layerCount()} layers, ${layers0} before the edits`)
  from = acdev.lastSeq()
  const savedAs = join(run, 'saved-as.psd')
  acdev.choose('save', savedAs)
  acdev.press('s', 'Meta', 'Shift')
  line = await saveLine(from)
  await until('saved-as.psd to be written', 30_000, () => (existsSync(savedAs) ? true : null))
  const preset = devLog ? (readFileSync(devLog, 'utf8').split('\n').filter((l) => l.includes('saved-as.psd') && l.includes('preset answer')).pop() ?? '') : ''
  const startsIn = /\(starts in (.*)\): using the preset answer/.exec(preset)?.[1] ?? null
  const folderOk = startsIn === null || startsIn === `Some("${run}")`
  const folderNote = !devLog ? 'start folder not checked (no --dev-log)' : startsIn === null ? 'the runtime does not log a start folder' : `starts in ${startsIn}`
  check('Save As of the opened PSD asks, starting in its folder when the runtime supports startIn', line === '[save] ask opened.psd' && folderOk, `${line}; ${folderNote}`)
  await clean('Save As of the reopened PSD')
  await close()

  await open(pngFile)
  const pngBefore = stamp(pngFile)
  await edit()
  from = acdev.lastSeq()
  const pngPsd = join(run, 'flat.psd')
  acdev.choose('save', pngPsd)
  acdev.press('s', 'Meta')
  line = await saveLine(from)
  await clean('⌘S on the opened PNG')
  check('⌘S on an opened PNG asks for a PSD named after it', line.startsWith('[save] ask flat.psd: flat.png is a PNG file') && existsSync(pngPsd) && stamp(pngFile) === pngBefore, line)
  from = acdev.lastSeq()
  await edit()
  acdev.press('s', 'Meta')
  line = await saveLine(from)
  await clean('second ⌘S on the PNG document')
  check('after Save As the PNG document saves in place to its PSD', line === '[save] in place flat.psd', line)
  await close()

  acdev.press('n', 'Meta')
  await until('the New dialog', 15_000, () => (acdev.modal() ? true : null))
  acdev.press('Enter')
  await until('the untitled document', 30_000, () => (title().startsWith('Untitled') ? true : null))
  from = acdev.lastSeq()
  const untitled = join(run, 'untitled.psd')
  acdev.choose('save', untitled)
  acdev.press('s', 'Meta')
  line = await saveLine(from)
  await until('untitled.psd to be written', 30_000, () => (existsSync(untitled) ? true : null))
  check('⌘S on an untitled document asks', /^\[save\] ask Untitled-\d+\.psd$/.test(line), line)
  from = acdev.lastSeq()
  acdev.choose('save', '--cancel')
  acdev.press('s', 'Meta', 'Shift')
  line = await saveLine(from)
  check('Save As always asks, suggesting the saved name', line === '[save] ask untitled.psd', line)
  await sleep(1000)
  await close()

  const added = documentsList().filter((n) => !documentsBefore.includes(n))
  check('nothing new in ~/Documents', added.length === 0, added.length ? `new: ${added.join(', ')}` : 'unchanged')

  const failed = results.filter((r) => !r.ok)
  console.log(`save-target: ${results.length - failed.length} / ${results.length} passed; files in ${run}`)
  process.exit(failed.length ? 1 : 0)
}

main().catch((error: unknown) => {
  console.error(`save-target: ${(error as Error).message}`)
  process.exit(1)
})
