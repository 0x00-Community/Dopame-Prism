import { createHash } from 'node:crypto'
import { copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs'
import { homedir } from 'node:os'
import { basename, join } from 'node:path'
import { encodePng } from '../tools/lib/png.ts'
import { Acdev, RECOVER, ROOT, sleep, until } from './lib/acdev.ts'
import { ACTIVE_TAB_TITLE, ANY_TAB_DIRTY, LAYER_COUNT, TAB_TEXTS } from './lib/dom.ts'
import { EditorUi } from './lib/ui.ts'

const FIXTURE = join(ROOT, 'native', 'tests', 'fixtures', 'psd-tools-type-layer.psd')
const LINKED = join(ROOT, 'native', 'tests', 'fixtures', 'psd-tools-placedLayer.psd')
const PRECHECK = 'Before saving '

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
const ui = new EditorUi(acdev)
const shots = join(dir, 'shots')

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
  const precheck = await until(`${what}: the dirty marker to clear or the save precheck`, 60_000, () => (!dirty() ? 'clean' : acdev.modal()?.startsWith(PRECHECK) ? 'asked' : null))
  if (precheck === 'asked') {
    acdev.press('Enter')
    await until(`${what}: the dirty marker to clear`, 60_000, () => (dirty() ? null : true))
  }
  await sleep(500)
}

async function dismissOpenReport(): Promise<void> {
  if (acdev.modal()?.endsWith('Compatibility')) {
    acdev.press('Escape')
    await until('the open report to close', 10_000, () => (acdev.modal() === null ? true : null))
  }
}

function sha(file: string): string {
  return createHash('sha256').update(readFileSync(file)).digest('hex')
}

function saveLines(from: number, prefix: string): string[] {
  return acdev.consoleLines(from + 1).map((l) => l.text).filter((t) => t.startsWith(prefix))
}

async function precheckShown(what: string): Promise<string> {
  return await until(`${what}: the save precheck`, 60_000, () => {
    const m = acdev.modal()
    return m?.startsWith(PRECHECK) ? m : null
  })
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
  await dismissOpenReport()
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

async function written(from: number, file: string): Promise<void> {
  const name = basename(file)
  await until(`${name} to be written and the document to take its name`, 30_000, () => {
    const line = saveLines(from, `[save] write ${name} `).pop()
    return line !== undefined && existsSync(file) && line.endsWith(` ${sha(file)}`) && title().startsWith(name) ? true : null
  })
}

const SAME_ENTRY = `(async () => {
  const [opened] = await showOpenFilePicker()
  const picked = await showSaveFilePicker({ suggestedName: opened.name })
  return [await opened.isSameEntry(picked), await picked.isSameEntry(opened)]
})()`

function fileIdentity(run: string): void {
  const file = join(run, 'identity.psd')
  writeFileSync(file, 'identity')
  acdev.choose('open', file)
  acdev.choose('save', file)
  const same = acdev.page<[boolean, boolean]>(SAME_ENTRY)
  check('a file opened and then picked again in Save As is the same entry (the runtime has O42 file identity)', same[0] && same[1], `isSameEntry ${JSON.stringify(same)}`)
}

async function settleWithoutPrecheck(what: string, from: number): Promise<boolean> {
  const state = await until(`${what}: the dirty marker to clear`, 60_000, () => (!dirty() ? 'clean' : acdev.modal()?.startsWith(PRECHECK) ? 'asked' : null))
  await sleep(800)
  return state === 'clean' && saveLines(from, '[save] precheck ').length === 0
}

async function precheckFlow(run: string, permission: boolean): Promise<void> {
  mkdirSync(shots, { recursive: true })
  const original = join(run, 'linked.psd')
  copyFileSync(LINKED, original)
  await open(original)
  await edit()
  const hash0 = sha(original)
  const stat0 = stamp(original)
  let from = acdev.lastSeq()
  if (permission) queueWrite()
  else acdev.choose('save', original)
  acdev.press('s', 'Meta')
  const label = await precheckShown('first ⌘S on linked.psd')
  acdev.shot(join(shots, 'precheck-before-write.png'))
  const asked = saveLines(from, '[save] precheck ')
  acdev.press('Escape')
  await until('the precheck to close', 10_000, () => (acdev.modal() === null ? true : null))
  await sleep(800)
  acdev.shot(join(shots, 'precheck-cancelled-dirty.png'))
  check(
    'Cancel in the precheck before overwriting the opened PSD writes nothing and keeps its hash and the dirty marker',
    asked.length === 1 && /: 2 from opening/.test(asked[0] ?? '') && saveLines(from, '[save] write ').length === 0 && saveLines(from, '[save] cancelled ').length === 1 && sha(original) === hash0 && stamp(original) === stat0 && dirty(),
    `${label}; ${asked[0] ?? 'no [save] precheck line'}; writes ${saveLines(from, '[save] write ').length}; dirty ${dirty()}`,
  )

  from = acdev.lastSeq()
  const copy = join(run, 'linked copy.psd')
  if (!permission) acdev.choose('save', original)
  acdev.press('s', 'Meta')
  await precheckShown('second ⌘S on linked.psd')
  acdev.choose('save', copy)
  await ui.clickText('[aria-modal="true"] button', 'Save a Copy…')
  await until('the copy to be written', 30_000, () => (existsSync(copy) && saveLines(from, '[save] write ').length > 0 ? true : null))
  await sleep(800)
  let writes = saveLines(from, '[save] write ')
  check(
    'Save a Copy writes the prechecked asset once to the copy and leaves the original and the dirty marker',
    writes.length === 1 && writes[0] === `[save] write linked copy.psd ${sha(copy)}` && sha(original) === hash0 && dirty(),
    `${writes.join(' | ')}; original ${sha(original) === hash0 ? 'unchanged' : 'changed'}; dirty ${dirty()}`,
  )

  from = acdev.lastSeq()
  if (!permission) acdev.choose('save', original)
  acdev.press('s', 'Meta')
  await precheckShown('third ⌘S on linked.psd')
  acdev.press('Enter')
  await until('the dirty marker to clear after Replace', 60_000, () => (dirty() ? null : true))
  await sleep(800)
  writes = saveLines(from, '[save] write ')
  check(
    'Replace writes the prechecked asset exactly once over the opened PSD',
    writes.length === 1 && writes[0] === `[save] write linked.psd ${sha(original)}` && sha(original) !== hash0,
    writes.join(' | ') || 'no write',
  )

  await edit()
  from = acdev.lastSeq()
  const hash1 = sha(original)
  acdev.press('s', 'Meta')
  const quiet = await settleWithoutPrecheck('repeated ⌘S on linked.psd', from)
  writes = saveLines(from, '[save] write ')
  check('a repeated ⌘S with nothing new to report writes once without asking', quiet && writes.length === 1 && sha(original) !== hash1, writes.join(' | ') || 'no write')

  from = acdev.lastSeq()
  const psb = join(run, 'linked.psb')
  acdev.choose('save', psb)
  acdev.press('s', 'Meta', 'Shift')
  await until('linked.psb to be written', 30_000, () => (existsSync(psb) && saveLines(from, '[save] write ').length > 0 ? true : null))
  const quietPsb = await settleWithoutPrecheck('Save As linked.psb', from)
  writes = saveLines(from, '[save] write ')
  check('Save As to a new PSB with nothing to report writes once without asking', quietPsb && writes.length === 1 && writes[0] === `[save] write linked.psb ${sha(psb)}`, writes.join(' | '))
  await close()

  await open(psb)
  await edit()
  const psb0 = sha(psb)
  from = acdev.lastSeq()
  if (permission) queueWrite()
  else acdev.choose('save', psb)
  acdev.press('s', 'Meta')
  await precheckShown('⌘S on the reopened PSB')
  acdev.press('Escape')
  await until('the precheck to close', 10_000, () => (acdev.modal() === null ? true : null))
  await sleep(800)
  check('Cancel before overwriting a reopened PSB writes nothing', saveLines(from, '[save] write ').length === 0 && sha(psb) === psb0 && dirty(), `writes ${saveLines(from, '[save] write ').length}`)

  from = acdev.lastSeq()
  acdev.choose('save', psb)
  acdev.press('s', 'Meta', 'Shift')
  const again = await precheckShown('Save As over the reopened PSB')
  acdev.press('Enter')
  await until('the dirty marker to clear after Save As', 60_000, () => (dirty() ? null : true))
  await sleep(800)
  writes = saveLines(from, '[save] write ')
  check('Save As over the opened PSB asks first, then writes the prechecked asset once', writes.length === 1 && writes[0] === `[save] write linked.psb ${sha(psb)}` && sha(psb) !== psb0, `${again}; ${writes.join(' | ')}`)
  await close()
}

async function copyAsked(what: string, from: number, run: () => Promise<void>): Promise<string> {
  await run()
  const label = await precheckShown(what)
  return `${label}: ${acdev.page<string>(`document.querySelector('[aria-modal="true"] .dialog-title')?.textContent ?? ''`)}; ${saveLines(from, '[save] precheck ').join(' | ')}`
}

async function closeDiscarding(): Promise<void> {
  const n = tabs().length
  acdev.press('w', 'Meta')
  await until('the Save changes prompt', 15_000, () => (acdev.modal() === 'Save changes' ? true : null))
  await ui.clickText('[aria-modal="true"] button', 'Don’t Save')
  await until('the document to close', 15_000, () => (tabs().length === n - 1 ? true : null))
}

async function closeModal(): Promise<void> {
  acdev.press('Escape')
  await until('the precheck to close', 10_000, () => (acdev.modal() === null ? true : null))
  await sleep(800)
}

async function exportFlow(run: string): Promise<void> {
  const flat = join(run, 'export.png')
  writeFileSync(flat, png(64, 48))
  await open(flat)
  await edit()
  const flat0 = sha(flat)
  const quickExport = async () => ui.menu('File', 'Quick Export as PNG…')

  let from = acdev.lastSeq()
  acdev.choose('save', flat)
  let asked = await copyAsked('Quick Export onto the opened PNG', from, quickExport)
  acdev.shot(join(shots, 'export-onto-original.png'))
  await closeModal()
  check(
    'Quick Export onto the opened PNG asks before replacing it; Cancel writes nothing and keeps the dirty marker',
    saveLines(from, '[save] write ').length === 0 && saveLines(from, '[save] cancelled ').length === 1 && sha(flat) === flat0 && dirty(),
    `${asked}; writes ${saveLines(from, '[save] write ').length}; dirty ${dirty()}`,
  )

  from = acdev.lastSeq()
  acdev.choose('save', flat)
  asked = await copyAsked('Quick Export onto the opened PNG, Replace', from, quickExport)
  acdev.press('Enter')
  await until('the replacing export to be written', 30_000, () => (saveLines(from, '[save] write ').length > 0 ? true : null))
  await sleep(800)
  let writes = saveLines(from, '[save] write ')
  check('Replace writes the export once over the opened PNG and the document stays unsaved', writes.length === 1 && writes[0] === `[save] write export.png ${sha(flat)}` && dirty(), `${writes.join(' | ')}; dirty ${dirty()}`)

  from = acdev.lastSeq()
  const out = join(run, 'export-out.png')
  acdev.choose('save', out)
  await quickExport()
  await until('export-out.png to be written', 30_000, () => (existsSync(out) && saveLines(from, '[save] write ').length > 0 ? true : null))
  await sleep(800)
  writes = saveLines(from, '[save] write ')
  check(
    'Quick Export to a new file with nothing lost writes once without asking and keeps the dirty marker',
    writes.length === 1 && saveLines(from, '[save] precheck ').length === 0 && writes[0] === `[save] write export-out.png ${sha(out)}` && dirty(),
    `${writes.join(' | ')}; prechecks ${saveLines(from, '[save] precheck ').length}; dirty ${dirty()}`,
  )

  from = acdev.lastSeq()
  const flat1 = sha(flat)
  acdev.choose('save', flat)
  asked = await copyAsked('Export As onto the opened PNG', from, async () => {
    acdev.press('w', 'Meta', 'Alt', 'Shift')
    await until('the Export As dialog', 10_000, () => (acdev.modal() === 'Export As' ? true : null))
    await ui.clickText('[aria-modal="true"] button', 'Export')
  })
  acdev.shot(join(shots, 'export-as-onto-original.png'))
  await closeModal()
  check('Export As onto the opened PNG asks; Cancel writes nothing', saveLines(from, '[save] write ').length === 0 && sha(flat) === flat1 && dirty(), `${asked}; writes ${saveLines(from, '[save] write ').length}`)
  await closeDiscarding()

  const layered = join(run, 'linked-copy-target.psd')
  copyFileSync(LINKED, layered)
  await open(layered)
  await edit()
  const layered0 = sha(layered)
  const saveCopy = async () => {
    acdev.press('s', 'Meta', 'Alt')
    await until('the Save a Copy dialog', 10_000, () => (acdev.modal()?.startsWith('Save a Copy') ? true : null))
    acdev.press('Enter')
  }
  from = acdev.lastSeq()
  acdev.choose('save', layered)
  asked = await copyAsked('Save a Copy (PSD) onto the opened PSD', from, saveCopy)
  acdev.shot(join(shots, 'save-copy-onto-original.png'))
  await closeModal()
  check(
    'Save a Copy as PSD onto the opened PSD lists what opening changed and asks; Cancel writes nothing',
    /: 2 from opening/.test(saveLines(from, '[save] precheck ')[0] ?? '') && saveLines(from, '[save] write ').length === 0 && sha(layered) === layered0 && dirty(),
    `${asked}; writes ${saveLines(from, '[save] write ').length}`,
  )

  from = acdev.lastSeq()
  const copy = join(run, 'linked-copy-target copy.psd')
  acdev.choose('save', copy)
  await saveCopy()
  await until('the PSD copy to be written', 30_000, () => (existsSync(copy) && saveLines(from, '[save] write ').length > 0 ? true : null))
  await sleep(800)
  writes = saveLines(from, '[save] write ')
  check(
    'Save a Copy as PSD to a new file writes once, leaves the original and keeps the dirty marker',
    writes.length === 1 && writes[0] === `[save] write linked-copy-target copy.psd ${sha(copy)}` && sha(layered) === layered0 && dirty(),
    `${writes.join(' | ')}; prechecks ${saveLines(from, '[save] precheck ').length}; dirty ${dirty()}`,
  )
  await closeDiscarding()
}

const TOAST_AND_DIALOG = `(() => {
  const t = document.querySelector('.notice-toast')
  const ds = document.querySelectorAll('.dialog-backdrop .dialog')
  const d = ds[ds.length - 1]
  if (!t || !d) return null
  const a = t.getBoundingClientRect()
  const b = d.getBoundingClientRect()
  const r = (x) => [Math.round(x.left), Math.round(x.top), Math.round(x.right), Math.round(x.bottom)]
  return { toast: r(a), dialog: r(b), visible: getComputedStyle(t).visibility !== 'hidden', overlap: a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom, centred: Math.abs(a.left + a.right - b.left - b.right) <= 4 }
})()`

interface ToastAndDialog {
  readonly toast: number[]
  readonly dialog: number[]
  readonly visible: boolean
  readonly overlap: boolean
  readonly centred: boolean
}

async function depthFlow(run: string): Promise<void> {
  const flat = join(run, 'deep.png')
  writeFileSync(flat, png(64, 48))
  await open(flat)
  await ui.menu('Image', 'Mode', '16 Bits/Channel')
  await until('the document to turn 16-bit', 15_000, () => (dirty() ? true : null))

  let from = acdev.lastSeq()
  const jpeg = join(run, 'deep.jpg')
  acdev.choose('save', jpeg)
  const asked = await copyAsked('Export As JPEG of a 16-bit document', from, () => ui.menu('File', 'Export As JPEG…'))
  acdev.shot(join(shots, 'jpeg-16bit-before-write.png'))
  const before = saveLines(from, '[save] write ').length
  const body = acdev.page<string>(`document.querySelector('[aria-modal="true"]')?.textContent ?? ''`)
  acdev.press('Enter')
  await until('deep.jpg to be written', 30_000, () => (existsSync(jpeg) && saveLines(from, '[save] write ').length > 0 ? true : null))
  await sleep(500)
  const writes = saveLines(from, '[save] write ')
  check('Export As JPEG of a 16-bit document lists the 8-bit change before anything is written', /16 bits per channel saved as 8/.test(body) && before === 0, `${asked}; writes before the answer ${before}`)
  check('the JPEG export wrote nothing before the answer and once after it', before === 0 && writes.length === 1 && writes[0] === `[save] write deep.jpg ${sha(jpeg)}` && dirty(), writes.join(' | '))

  from = acdev.lastSeq()
  acdev.choose('save', join(run, 'deep-toast.png'))
  await ui.menu('File', 'Quick Export as PNG…')
  await until('the export toast', 30_000, () => (acdev.page<boolean>(`!!document.querySelector('.notice-toast')`) ? true : null))
  acdev.press('i', 'Meta', 'Alt')
  await until('the Image Size dialog', 10_000, () => (acdev.modal() ? true : null))
  await sleep(400)
  const placed = acdev.page<ToastAndDialog | null>(TOAST_AND_DIALOG)
  acdev.shot(join(shots, 'toast-beside-dialog.png'))
  check('a toast shown before a dialog opens moves beside the dialog once it is placed, centred on it and off it', placed !== null && placed.visible && !placed.overlap && placed.centred, JSON.stringify(placed))
  acdev.press('Escape')
  await until('the Image Size dialog to close', 10_000, () => (acdev.modal() === null ? true : null))
  await sleep(500)
  await closeDiscarding()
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
  fileIdentity(run)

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
  await written(from, savedAs)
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
  await written(from, untitled)
  check('⌘S on an untitled document asks', /^\[save\] ask Untitled-\d+\.psd$/.test(line), line)
  from = acdev.lastSeq()
  acdev.choose('save', '--cancel')
  acdev.press('s', 'Meta', 'Shift')
  line = await saveLine(from)
  check('Save As always asks, suggesting the saved name', line === '[save] ask untitled.psd', line)
  await sleep(1000)
  await close()

  await precheckFlow(run, permission)
  await exportFlow(run)
  await depthFlow(run)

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
