import { spawnSync } from 'node:child_process'
import { copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs'
import { homedir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { deflateSync } from 'node:zlib'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const CLI = process.env.ACDEV_CLI ?? join(ROOT, '..', 'build', 'acdev-o22')
const WEB = process.env.ACDEV_WEB ?? /"id"\s*:\s*"([^"]+)"/.exec(readFileSync(join(ROOT, 'acde.config.jsonc'), 'utf8'))?.[1] ?? 'dopame-prism'
const FIXTURE = join(ROOT, 'native', 'tests', 'fixtures', 'psd-tools-type-layer.psd')
const RECOVER = 'Recover Documents'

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

function cli(cmd: string, ...args: string[]): string {
  const r = spawnSync(CLI, [cmd, '--session', session, ...args], { encoding: 'utf8', maxBuffer: 64 << 20 })
  if (r.status !== 0) throw new Error(`acdev ${cmd} failed: ${r.error?.message ?? r.stderr.trim()}`)
  return r.stdout
}

function page<T>(expr: string): T {
  return JSON.parse(cli('eval', WEB, expr)) as T
}

function press(key: string, ...mods: string[]): void {
  const events = [
    ...mods.map((m) => ({ type: 'keydown', key: m })),
    { type: 'keydown', key },
    { type: 'keyup', key },
    ...[...mods].reverse().map((m) => ({ type: 'keyup', key: m })),
  ]
  cli('input', WEB, JSON.stringify(events))
}

const sleep = (ms: number): Promise<void> => new Promise((resolve) => setTimeout(resolve, ms))

async function until<T>(what: string, timeoutMs: number, probe: () => T | null): Promise<T> {
  const t0 = Date.now()
  for (;;) {
    let got: T | null = null
    try {
      got = probe()
    } catch {
      got = null
    }
    if (got !== null) return got
    if (Date.now() - t0 > timeoutMs) throw new Error(`timed out after ${timeoutMs} ms waiting for ${what}`)
    await sleep(250)
  }
}

interface Line {
  readonly seq: number
  readonly text: string
}

function consoleLines(since: number | null): Line[] {
  const out: Line[] = []
  for (const line of cli('console', '--web', WEB, ...(since === null ? [] : ['--since', String(since)])).split('\n')) {
    const m = /^\s*(\d+)\s+\w+\s+\S+\s+(.*)$/.exec(line)
    if (m) out.push({ seq: Number(m[1]), text: m[2]! })
  }
  return out
}

function lastSeq(): number {
  const lines = consoleLines(null)
  return lines.length > 0 ? lines[lines.length - 1]!.seq : 0
}

const modal = (): string | null => page<string | null>(`document.querySelector('[aria-modal="true"]')?.getAttribute('aria-label') ?? null`)
const tabs = (): string[] => page<string[]>("[...document.querySelectorAll('.doc-tab')].map((t) => t.textContent ?? '')")
const title = (): string => page<string>("document.querySelector('.doc-tab[aria-selected=\"true\"]')?.textContent ?? ''")
const layerCount = (): number => page<number>("document.querySelectorAll('.layers-list .layer-row[data-id]').length")
const dirty = (): boolean => page<boolean>("[...document.querySelectorAll('.doc-tab')].some((t) => /\\*/.test(t.textContent ?? ''))")

async function clearRecover(): Promise<void> {
  for (let i = 0; i < 10; i++) {
    const open = modal()
    if (open === null) return
    if (open !== RECOVER) throw new Error(`the "${open}" dialog is open; this check needs a page with no dialog`)
    press('Escape')
    await sleep(400)
  }
}

async function saveLine(from: number): Promise<string> {
  const line = await until('a [save] line', 20_000, () => consoleLines(from + 1).find((l) => l.text.startsWith('[save] ')) ?? null)
  return line.text
}

async function clean(what: string): Promise<void> {
  await until(`${what}: the dirty marker to clear`, 60_000, () => (dirty() ? null : true))
  await sleep(500)
  if (modal() === 'PSD Compatibility') {
    press('Escape')
    await until('the PSD Compatibility report to close', 10_000, () => (modal() === null ? true : null))
  }
}

async function edit(): Promise<void> {
  const n = layerCount()
  press('j', 'Meta')
  await until('the duplicated layer', 15_000, () => (layerCount() === n + 1 && dirty() ? true : null))
}

async function open(file: string): Promise<void> {
  const n = tabs().length
  cli('choose', 'open', file)
  press('o', 'Meta')
  await until(`${file} to open`, 60_000, () => (tabs().length === n + 1 ? true : null))
  await sleep(500)
}

async function close(): Promise<void> {
  const n = tabs().length
  press('w', 'Meta')
  await until('the document to close without asking', 15_000, () => (tabs().length === n - 1 ? true : modal() ? (() => { throw new Error(`closing asked: ${modal()}`) })() : null))
}

function queueWrite(): string | null {
  try {
    cli('choose', 'write')
    return null
  } catch (error) {
    return (error as Error).message
  }
}

function stamp(file: string): string {
  const s = statSync(file)
  return `${s.size}:${s.mtimeMs}`
}

function crc32(bytes: Uint8Array): number {
  let c = ~0
  for (const b of bytes) {
    c ^= b
    for (let k = 0; k < 8; k++) c = (c >>> 1) ^ (0xedb88320 & -(c & 1))
  }
  return ~c >>> 0
}

function png(w: number, h: number): Buffer {
  const chunk = (type: string, data: Buffer) => {
    const body = Buffer.concat([Buffer.from(type, 'latin1'), data])
    const out = Buffer.alloc(body.length + 8)
    out.writeUInt32BE(data.length, 0)
    body.copy(out, 4)
    out.writeUInt32BE(crc32(body), body.length + 4)
    return out
  }
  const ihdr = Buffer.alloc(13)
  ihdr.writeUInt32BE(w, 0)
  ihdr.writeUInt32BE(h, 4)
  ihdr.set([8, 2, 0, 0, 0], 8)
  const raw = Buffer.alloc((w * 3 + 1) * h)
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) raw.set([x * 4, y * 4, 160], y * (w * 3 + 1) + 1 + x * 3)
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))])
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
  let from = lastSeq()
  let before = stamp(psd)
  const inode0 = statSync(psd).ino
  const noWrite = queueWrite()
  const permission = noWrite === null
  console.log(permission ? 'path: the runtime asks for write permission (queued `acdev choose write`)' : `path: picker (\`acdev choose write\` refused: ${noWrite.split('\n')[0]})`)
  if (!permission) cli('choose', 'save', psd)
  press('s', 'Meta')
  let line = await saveLine(from)
  await clean('first ⌘S on the opened PSD')
  const firstDetail = `${line} (opened.psd ${before} → ${stamp(psd)}, inode ${inode0} → ${statSync(psd).ino})`
  if (permission) check('first ⌘S on an opened PSD writes in place after the write permission', line === '[save] in place opened.psd' && stamp(psd) !== before, firstDetail)
  else check('first ⌘S on an opened read-only PSD asks and the picker targets that file', line.startsWith('[save] ask opened.psd') && stamp(psd) !== before, firstDetail)

  await edit()
  from = lastSeq()
  before = stamp(psd)
  press('s', 'Meta')
  line = await saveLine(from)
  await clean('second ⌘S')
  check('second ⌘S writes in place without a picker', line === '[save] in place opened.psd' && stamp(psd) !== before, `${line} (opened.psd ${before} → ${stamp(psd)})`)

  await close()
  await open(psd)
  check('reopened PSD has both edits', layerCount() === layers0 + 2, `${layerCount()} layers, ${layers0} before the edits`)
  from = lastSeq()
  const savedAs = join(run, 'saved-as.psd')
  cli('choose', 'save', savedAs)
  press('s', 'Meta', 'Shift')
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
  from = lastSeq()
  const pngPsd = join(run, 'flat.psd')
  cli('choose', 'save', pngPsd)
  press('s', 'Meta')
  line = await saveLine(from)
  await clean('⌘S on the opened PNG')
  check('⌘S on an opened PNG asks for a PSD named after it', line.startsWith('[save] ask flat.psd: flat.png is a PNG file') && existsSync(pngPsd) && stamp(pngFile) === pngBefore, line)
  from = lastSeq()
  await edit()
  press('s', 'Meta')
  line = await saveLine(from)
  await clean('second ⌘S on the PNG document')
  check('after Save As the PNG document saves in place to its PSD', line === '[save] in place flat.psd', line)
  await close()

  press('n', 'Meta')
  await until('the New dialog', 15_000, () => (modal() ? true : null))
  press('Enter')
  await until('the untitled document', 30_000, () => (title().startsWith('Untitled') ? true : null))
  from = lastSeq()
  const untitled = join(run, 'untitled.psd')
  cli('choose', 'save', untitled)
  press('s', 'Meta')
  line = await saveLine(from)
  await until('untitled.psd to be written', 30_000, () => (existsSync(untitled) ? true : null))
  check('⌘S on an untitled document asks', /^\[save\] ask Untitled-\d+\.psd$/.test(line), line)
  from = lastSeq()
  cli('choose', 'save', '--cancel')
  press('s', 'Meta', 'Shift')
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
