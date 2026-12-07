import { execSync } from 'node:child_process'
import { mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { encodePng } from '../tools/lib/png.ts'
import { Acdev, sleep, until, WEB } from './lib/acdev.ts'
import { EditorUi } from './lib/ui.ts'

function usage(): never {
  console.error('usage: bun e2e/journal-recovery.ts --session <acdev dev pid> --dir <scratch folder> --phase lost|prepare|damaged')
  console.error('       bun e2e/journal-recovery.ts --dir <scratch folder> --phase corrupt --data-dir <worker data dir>')
  console.error('lost: an edit in flight when the image engine is killed. A Red-only Fill is sent again exactly as built')
  console.error('      (only red changes); a Place Embedded backed by a released upload is reported as not re-applied.')
  console.error('prepare: leaves an unsaved document with several edits. Stop the session, run corrupt, start it again, run damaged.')
  console.error('corrupt: damages a middle record of that journal and leaves a temporary file next to it.')
  console.error('damaged: the Recover dialog and the notice say where the journal stopped and that files were kept.')
  process.exit(2)
}

let session = process.env.ACDEV_SESSION ?? ''
let dir = ''
let phase = ''
let dataDir = ''
for (let i = 2; i < process.argv.length; i++) {
  const a = process.argv[i]
  if (a === '--session') session = process.argv[++i] ?? ''
  else if (a === '--dir') dir = process.argv[++i] ?? ''
  else if (a === '--phase') phase = process.argv[++i] ?? ''
  else if (a === '--data-dir') dataDir = process.argv[++i] ?? ''
  else usage()
}
if (!dir || !['lost', 'prepare', 'corrupt', 'damaged'].includes(phase)) usage()
if (phase === 'corrupt' ? !dataDir : !session) usage()

const acdev = new Acdev(session || null)
const ui = new EditorUi(acdev)
const shots = join(dir, 'shots')
mkdirSync(shots, { recursive: true })
const results: { name: string; ok: boolean }[] = []

function check(name: string, ok: boolean, detail: string): void {
  results.push({ name, ok })
  console.log(`${ok ? 'PASS' : 'FAIL'} ${name}: ${detail}`)
}

const RPC = `async (method, payload) => {
    const json = new TextEncoder().encode(JSON.stringify({ protocol_version: '1.0', request_id: 'e2e-' + Math.random(), method, trace_id: 'e2e', payload }))
    const body = new Uint8Array(4 + json.byteLength)
    new DataView(body.buffer).setUint32(0, json.byteLength, true)
    body.set(json, 4)
    const buf = new Uint8Array(await (await fetch('/rpc', { method: 'POST', body, headers: { 'content-type': 'application/x-dopame-frame' } })).arrayBuffer())
    const n = new DataView(buf.buffer).getUint32(0, true)
    return { reply: JSON.parse(new TextDecoder().decode(buf.subarray(4, 4 + n))), bin: buf.slice(4 + n) }
  }`

const HOLD = `(() => {
  if (!globalThis.__e2eFetch) globalThis.__e2eFetch = globalThis.fetch
  const real = globalThis.__e2eFetch
  globalThis.__e2eHeld = null
  globalThis.fetch = async (url, init) => {
    const body = init?.body
    if (globalThis.__e2eHeld === null && body instanceof Uint8Array && body.byteLength > 4) {
      const n = new DataView(body.buffer, body.byteOffset, body.byteLength).getUint32(0, true)
      const env = JSON.parse(new TextDecoder().decode(body.subarray(4, 4 + n)))
      if (env.method === 'edit.commit') {
        let go
        const gate = new Promise((resolve) => (go = resolve))
        globalThis.__e2eHeld = { transaction: env.payload.transaction, key: env.idempotency_key, release: go }
        await gate
        globalThis.fetch = real
      }
    }
    return real(url, init)
  }
  return true
})()`

const HELD = `globalThis.__e2eHeld ? { transaction: globalThis.__e2eHeld.transaction, key: globalThis.__e2eHeld.key } : null`
const RELEASE = `(globalThis.__e2eHeld.release(), true)`
const NOTICE = `document.querySelector('.notice-toast')?.textContent ?? null`

interface Held {
  readonly transaction: Record<string, unknown>
  readonly key: string
}

function workerPid(): string {
  const pattern = `[e]ditor-worker --data-dir .*${WEB.replace(/[^A-Za-z0-9_-]/g, '.')}`
  const pids = execSync(`pgrep -f '${pattern}' || true`).toString().trim().split('\n').filter(Boolean)
  if (pids.length !== 1) throw new Error(`expected one editor worker for ${WEB}, found ${pids.length}`)
  return pids[0]!
}

function pixel(x: number, y: number): number[] {
  return acdev.page<number[]>(`(async () => {
  const call = ${RPC}
  const doc = document.querySelector('.doc-tab.active')?.getAttribute('data-document-id')
  const layer = [...document.querySelectorAll('[data-layer-id]')].at(-1)?.getAttribute('data-layer-id')
  const { reply, bin } = await call('layer.read', { document_id: doc, layer_id: layer, rect: { x: ${x}, y: ${y}, w: 1, h: 1 } })
  if (!reply.ok) throw new Error(JSON.stringify(reply.error))
  return [...bin.slice(0, 4)]
})()`)
}

async function newDocument(): Promise<void> {
  const n = ui.tabs()
  acdev.press('n', 'Meta')
  await sleep(800)
  acdev.press('Enter')
  await until('the new document', 20_000, () => (ui.tabs() === n + 1 ? true : null))
  await sleep(800)
}

async function killWithHeldCommit(what: string, act: () => void | Promise<void>): Promise<{ held: Held; notice: string }> {
  acdev.page<boolean>(HOLD)
  await act()
  const held = await until(`${what}: the edit to be sent`, 60_000, () => acdev.page<Held | null>(HELD))
  const pid = workerPid()
  execSync(`kill -STOP ${pid}`)
  acdev.page<boolean>(RELEASE)
  await sleep(400)
  execSync(`kill -9 ${pid}`)
  const notice = await until(`${what}: the restart notice`, 60_000, () => {
    const text = acdev.page<string | null>(NOTICE)
    return text?.startsWith('The image engine restarted') ? text : null
  }, 100)
  acdev.shot(join(shots, `${what}.png`))
  await sleep(3500)
  return { held, notice }
}

async function lost(): Promise<void> {
  acdev.requireScreen()
  await ui.settle()
  await newDocument()
  const white = pixel(10, 10)
  acdev.press('3', 'Meta')
  await sleep(500)
  const fill = await killWithHeldCommit('lost-red-fill', () => acdev.press('Backspace', 'Alt'))
  const after = pixel(10, 10)
  check('the held edit was a Red-only fill', fill.held.transaction.channel === 'red', JSON.stringify(fill.held.transaction).slice(0, 200))
  check('the notice says the fill was applied again', /“Fill[^”]*” was applied again/.test(fill.notice), fill.notice)
  check('only red changed after the re-send', white.join() === '255,255,255,255' && after.join() === '0,255,255,255', `before ${white.join()}, after ${after.join()}`)

  acdev.press('2', 'Meta')
  await sleep(300)
  const file = join(dir, 'place-large.png')
  const size = 4096
  const rgb = new Uint8Array(size * size * 3)
  let seed = 7
  for (let i = 0; i < rgb.length; i++) {
    seed = (seed * 1103515245 + 12345) >>> 0
    rgb[i] = seed >>> 24
  }
  writeFileSync(file, encodePng(rgb, size, size, 3))
  const layers = ui.layers().length
  const place = await killWithHeldCommit('lost-place-embedded', async () => {
    acdev.choose('open', file)
    await ui.menu('File', 'Place Embedded…')
  })
  await sleep(1000)
  check('the held edit placed an uploaded file', JSON.stringify(place.held.transaction).includes('"asset_id"'), JSON.stringify(place.held.transaction).slice(0, 200))
  check('the notice says Place Embedded was not applied again and why', place.notice.includes('“Place Embedded” was not applied again because the file it used is no longer available'), place.notice)
  check('no layer was placed', ui.layers().length === layers, `layers ${layers} -> ${ui.layers().length}`)
}

async function prepare(): Promise<void> {
  acdev.requireScreen()
  await ui.settle()
  await newDocument()
  for (let i = 0; i < 4; i++) {
    const n = ui.layers().length
    acdev.press('j', 'Meta')
    await until('the duplicated layer', 15_000, () => (ui.layers().length === n + 1 ? true : null))
    await sleep(300)
  }
  const id = acdev.page<string>(`document.querySelector('.doc-tab.active')?.getAttribute('data-document-id') ?? ''`)
  writeFileSync(join(dir, 'damaged-doc.txt'), `${id}\n${ui.title()}\n`)
  console.log(`prepared ${id} “${ui.title()}”; stop the session, then run --phase corrupt`)
}

function corrupt(): void {
  const [id] = readFileSync(join(dir, 'damaged-doc.txt'), 'utf8').split('\n')
  const journal = join(dataDir, 'journal')
  const wal = readdirSync(journal).find((n) => n === `${id}.wal`)
  if (!wal) throw new Error(`no ${id}.wal in ${journal}: ${readdirSync(journal).join(' ')}`)
  const bytes = readFileSync(join(journal, wal))
  const starts: number[] = []
  for (let i = 0; i + 3 < bytes.length; i++) if ((i === 0 || bytes[i - 1] === 0x0a) && bytes[i] === 0x52 && bytes[i + 1] === 0x31 && bytes[i + 2] === 0x20) starts.push(i)
  if (starts.length < 4) throw new Error(`${wal} has ${starts.length} records; prepare more edits`)
  const victim = starts[2]!
  const at = bytes.indexOf(0x7b, victim) + 2
  bytes[at] = bytes[at]! ^ 0x01
  writeFileSync(join(journal, wal), bytes)
  writeFileSync(join(journal, `${id}.pack.1234-5678-0.tmp`), Buffer.alloc(4096, 1))
  console.log(`flipped byte ${at} in record 3 of ${starts.length} of ${wal}; left ${id}.pack.1234-5678-0.tmp`)
}

async function damaged(): Promise<void> {
  acdev.requireScreen()
  const [, name] = readFileSync(join(dir, 'damaged-doc.txt'), 'utf8').split('\n')
  const stem = (name ?? '').replace(/ @.*$/, '').replace(/\*$/, '').trim()
  await until('the Recover Documents dialog', 60_000, () => (ui.recoverShown() ? true : null))
  acdev.shot(join(shots, 'damaged-1-dialog.png'))
  const dialog = acdev.page<string>(`document.querySelector('[aria-label="Recover Documents"]')?.textContent ?? ''`)
  check('the Recover dialog says where the journal stopped', dialog.includes(`“${stem}” stopped at step`), dialog)
  check('the Recover dialog says the unused recovery file was kept', dialog.includes('1 recovery file that no open or listed document uses was kept'), dialog)
  const status = ui.status()
  check('the status bar carries the same note', status.includes('was kept'), status)
  acdev.press('Enter')
  const notice = await until('the recovered-with-damage notice', 60_000, () => {
    const text = acdev.page<string | null>(NOTICE)
    return text?.includes('stopped at step') ? text : null
  }, 100)
  acdev.shot(join(shots, 'damaged-2-recovered.png'))
  check('the notice names the document and the last good revision', notice.includes(`“${stem}`) && /stopped at step \d+/.test(notice), notice)
}

if (phase === 'lost') await lost()
else if (phase === 'prepare') await prepare()
else if (phase === 'corrupt') corrupt()
else await damaged()
const failed = results.filter((r) => !r.ok)
if (results.length > 0) console.log(`${results.length - failed.length}/${results.length} checks passed`)
process.exit(failed.length === 0 ? 0 : 1)
