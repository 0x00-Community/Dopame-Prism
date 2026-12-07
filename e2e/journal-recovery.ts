import { execSync } from 'node:child_process'
import { mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { encodePng } from '../tools/lib/png.ts'
import { Acdev, sleep, until, WEB } from './lib/acdev.ts'
import { EditorUi } from './lib/ui.ts'

function usage(): never {
  console.error('usage: bun e2e/journal-recovery.ts --session <acdev dev pid> --dir <scratch folder> --phase lost|keys|twice|unreadable|prepare|damaged|after|legacy|alias|alias-after [--as <label>]')
  console.error('       bun e2e/journal-recovery.ts --dir <scratch folder> --phase corrupt|make-legacy --data-dir <worker data dir> [--as <label>]')
  console.error('lost: an edit in flight when the image engine is killed before it is written. A Red-only Fill is sent again')
  console.error('      exactly as built (only red changes); a Place Embedded names its file by content, which is uploaded again.')
  console.error('keys: the same two edits killed after they were written (kept, not applied twice); two queued edits across a')
  console.error('      restart (both applied, in order); an edit waiting behind one that is not in the image (reported blocked).')
  console.error('twice: the engine is killed under a Red-only Fill, then the restarted engine is killed while the page asks it')
  console.error('       about the fill; the next restart settles the fill once (applied again, only red changes).')
  console.error('unreadable: started with the journal folder unreadable (chmod 0300 <data dir>/journal before the session starts),')
  console.error('            the page says that nothing can be recovered, created or opened until the folder can be read.')
  console.error('prepare: leaves an unsaved document with several edits. Stop the session, run corrupt, start it again, run damaged.')
  console.error('corrupt: damages a middle record of that journal and leaves a temporary file and a cut copy next to it.')
  console.error('damaged: the Recover dialog says where the journal stopped; Clean Up… removes the kept files; the notice after recovery.')
  console.error('after: after another restart the removed files are not reported again and Recovery Files… lists nothing.')
  console.error('make-legacy (session stopped): rewrites the journal of `prepare --as legacy` in the layout of M455 and earlier.')
  console.error('legacy: the Recover dialog lists the older journal and it recovers with every layer.')
  console.error('alias: the engine is killed, the page recovers the open document under a new id; the old id points to it.')
  console.error('alias-after (after a full restart): the old id still points to the recovered journal.')
  process.exit(2)
}

let session = process.env.ACDEV_SESSION ?? ''
let dir = ''
let phase = ''
let dataDir = ''
let label = 'damaged'
for (let i = 2; i < process.argv.length; i++) {
  const a = process.argv[i]
  if (a === '--session') session = process.argv[++i] ?? ''
  else if (a === '--dir') dir = process.argv[++i] ?? ''
  else if (a === '--phase') phase = process.argv[++i] ?? ''
  else if (a === '--data-dir') dataDir = process.argv[++i] ?? ''
  else if (a === '--as') label = process.argv[++i] ?? ''
  else usage()
}
const OFFLINE = ['corrupt', 'make-legacy']
if (!dir || !['lost', 'keys', 'twice', 'unreadable', 'prepare', 'corrupt', 'damaged', 'after', 'make-legacy', 'legacy', 'alias', 'alias-after'].includes(phase)) usage()
if (OFFLINE.includes(phase) ? !dataDir : !session) usage()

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

// Lets the worker write and answer the held commit, then drops the answer as if the worker had died before sending
// it: the test kills the worker while the answer waits.
const HOLD_AFTER = `(() => {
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
        const held = { transaction: env.payload.transaction, key: env.idempotency_key, release: go, answered: null }
        globalThis.__e2eHeld = held
        const answer = await real(url, init)
        const bytes = new Uint8Array(await answer.arrayBuffer())
        held.answered = JSON.parse(new TextDecoder().decode(bytes.subarray(4, 4 + new DataView(bytes.buffer).getUint32(0, true)))).ok
        await gate
        globalThis.fetch = real
        const json = new TextEncoder().encode(JSON.stringify({ protocol_version: '1.0', request_id: env.request_id, ok: false, error: { code: 'INTERNAL_ERROR', message: 'worker exited (signal SIGKILL)', retryable: false } }))
        const out = new Uint8Array(4 + json.byteLength)
        new DataView(out.buffer).setUint32(0, json.byteLength, true)
        out.set(json, 4)
        return new Response(out, { status: 200, headers: { 'content-type': 'application/x-dopame-frame' } })
      }
    }
    return real(url, init)
  }
  return true
})()`

const ANSWERED = `globalThis.__e2eHeld?.answered ?? null`

// The next file upload fails as reading a file that is no longer there does: what the page sees when the file
// behind a Place cannot be read again for the restarted engine.
const FAIL_UPLOAD = `(() => {
  const real = globalThis.fetch
  globalThis.fetch = async (url, init) => {
    const body = init?.body
    if (body instanceof Uint8Array && body.byteLength > 4) {
      const n = new DataView(body.buffer, body.byteOffset, body.byteLength).getUint32(0, true)
      const env = JSON.parse(new TextDecoder().decode(body.subarray(4, 4 + n)))
      if (env.method === 'asset.begin') {
        globalThis.fetch = real
        throw new TypeError('the placed file can no longer be read')
      }
    }
    return real(url, init)
  }
  return true
})()`

// Holds the first request.status the recovering page sends, so the test can stop and kill the restarted worker
// with the question in flight.
const HOLD_STATUS = `(() => {
  const real = globalThis.fetch
  globalThis.__e2eStatus = null
  globalThis.fetch = async (url, init) => {
    const body = init?.body
    if (globalThis.__e2eStatus === null && body instanceof Uint8Array && body.byteLength > 4) {
      const n = new DataView(body.buffer, body.byteOffset, body.byteLength).getUint32(0, true)
      const env = JSON.parse(new TextDecoder().decode(body.subarray(4, 4 + n)))
      if (env.method === 'request.status') {
        let go
        const gate = new Promise((resolve) => (go = resolve))
        globalThis.__e2eStatus = { key: env.payload.idempotency_key, release: go }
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

// The backend stops restarting a worker that exits three times within a minute, so kills are kept 31 s apart.
const kills = { last: 0 }

async function spaceKills(): Promise<void> {
  const wait = kills.last + 31_000 - Date.now()
  if (wait > 0) await sleep(wait)
  kills.last = Date.now()
}

async function killWithHeldCommit(what: string, act: () => void | Promise<void>, afterRelease?: () => void): Promise<{ held: Held; notice: string }> {
  await spaceKills()
  acdev.page<boolean>(HOLD)
  await act()
  const held = await until(`${what}: the edit to be sent`, 60_000, () => acdev.page<Held | null>(HELD))
  const pid = workerPid()
  execSync(`kill -STOP ${pid}`)
  acdev.page<boolean>(RELEASE)
  await sleep(400)
  afterRelease?.()
  execSync(`kill -9 ${pid}`)
  const notice = await until(`${what}: the restart notice`, 60_000, () => {
    const text = acdev.page<string | null>(NOTICE)
    return text?.startsWith('The image engine restarted') ? text : null
  }, 100)
  acdev.shot(join(shots, `${what}.png`))
  await sleep(3500)
  return { held, notice }
}

// The held commit is written and answered by the worker, which is then killed before the page sees the answer.
async function killAfterWrite(what: string, act: () => void | Promise<void>): Promise<{ held: Held; notice: string; answered: boolean }> {
  await spaceKills()
  acdev.page<boolean>(HOLD_AFTER)
  await act()
  const held = await until(`${what}: the edit to be sent`, 60_000, () => acdev.page<Held | null>(HELD))
  const answered = await until(`${what}: the worker's answer`, 60_000, () => acdev.page<boolean | null>(ANSWERED))
  execSync(`kill -9 ${workerPid()}`)
  await sleep(500)
  acdev.page<boolean>(RELEASE)
  const notice = await until(`${what}: the restart notice`, 60_000, () => {
    const text = acdev.page<string | null>(NOTICE)
    return text?.startsWith('The image engine restarted') ? text : null
  }, 100)
  acdev.shot(join(shots, `${what}.png`))
  await sleep(3500)
  return { held, notice, answered }
}

function noisePng(name: string, size: number, start: number): string {
  const file = join(dir, name)
  const rgb = new Uint8Array(size * size * 3)
  let seed = start
  for (let i = 0; i < rgb.length; i++) {
    seed = (seed * 1103515245 + 12345) >>> 0
    rgb[i] = seed >>> 24
  }
  writeFileSync(file, encodePng(rgb, size, size, 3))
  return file
}

async function keys(): Promise<void> {
  acdev.requireScreen()
  await ui.settle()
  await newDocument()
  // A Green-only Fill written before the kill: the restarted engine has it, so it is kept and not applied twice.
  acdev.press('4', 'Meta')
  await sleep(500)
  const fill = await killAfterWrite('keys-1-green-fill-after-write', () => acdev.press('Backspace', 'Alt'))
  const after = pixel(10, 10)
  check('the held Green-only fill was written before the kill', fill.answered && fill.held.transaction.channel === 'green', JSON.stringify(fill.held.transaction).slice(0, 160))
  check('the notice says the fill was kept', /“Fill[^”]*” was kept/.test(fill.notice), fill.notice)
  check('only green changed, once', after.join() === '255,0,255,255', after.join())

  acdev.press('2', 'Meta')
  await sleep(300)
  const file = noisePng('place-after.png', 1024, 11)
  const layers = ui.layers().length
  const place = await killAfterWrite('keys-2-place-after-write', async () => {
    acdev.choose('open', file)
    await ui.menu('File', 'Place Embedded…')
  })
  await sleep(1000)
  check('the held Place named its file by content', JSON.stringify(place.held.transaction).includes('"asset_sha256"') && !JSON.stringify(place.held.transaction).includes('"asset_id"'), JSON.stringify(place.held.transaction).slice(0, 200))
  check('the notice says Place Embedded was kept', place.notice.includes('“Place Embedded” was kept'), place.notice)
  check('one layer was placed', ui.layers().length === layers + 1, `layers ${layers} -> ${ui.layers().length}`)

  // Two edits: the first held before it is written, the second queued behind it.
  const queued = ui.layers().length
  const two = await killWithHeldCommit('keys-3-two-queued-edits', async () => {
    acdev.press('j', 'Meta')
    await until('the first duplicate to be sent', 20_000, () => acdev.page<Held | null>(HELD))
    acdev.press('j', 'Meta')
    await sleep(500)
  })
  await sleep(1000)
  check('the notice says the held edit was applied again and the queued one after the restart', /was applied again/.test(two.notice) && /, which was waiting, was applied after the restart/.test(two.notice), two.notice)
  check('both duplicates are in the image', ui.layers().length === queued + 2, `layers ${queued} -> ${ui.layers().length}`)

  // A Place whose file cannot be read again by the time it would be sent again: it is not applied, and the edit
  // waiting behind it is reported blocked instead of being applied on a revision it was not made for. (The runtime's
  // File keeps the picked bytes, so removing or rewriting the file on disk does not do it; the upload is failed.)
  const gone = noisePng('place-gone.png', 512, 23)
  const blockedLayers = ui.layers().length
  const blocked = await killWithHeldCommit('keys-4-blocked-behind-a-lost-place', async () => {
    acdev.choose('open', gone)
    await ui.menu('File', 'Place Embedded…')
    await until('the Place to be sent', 60_000, () => acdev.page<Held | null>(HELD))
    acdev.press('j', 'Meta')
    await sleep(500)
  }, () => acdev.page<boolean>(FAIL_UPLOAD))
  await sleep(1000)
  check('the notice says the Place was not applied and the waiting edit was blocked', blocked.notice.includes('“Place Embedded” was not applied') && blocked.notice.includes('was waiting behind an edit that is not in the image, so it was not applied; do it again'), blocked.notice)
  check('neither edit is in the image', ui.layers().length === blockedLayers, `layers ${blockedLayers} -> ${ui.layers().length}`)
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
  check('the held edit named its file by content', JSON.stringify(place.held.transaction).includes('"asset_sha256"'), JSON.stringify(place.held.transaction).slice(0, 200))
  check('the notice says Place Embedded was applied again', place.notice.includes('“Place Embedded” was applied again'), place.notice)
  check('one layer was placed', ui.layers().length === layers + 1, `layers ${layers} -> ${ui.layers().length}`)
}

async function twice(): Promise<void> {
  acdev.requireScreen()
  await ui.settle()
  await newDocument()
  const white = pixel(10, 10)
  acdev.press('3', 'Meta')
  await sleep(500)
  acdev.page<boolean>(HOLD)
  acdev.press('Backspace', 'Alt')
  const held = await until('the fill to be sent', 60_000, () => acdev.page<Held | null>(HELD))
  const first = workerPid()
  execSync(`kill -STOP ${first}`)
  acdev.page<boolean>(RELEASE)
  await sleep(400)
  execSync(`kill -9 ${first}`)
  acdev.page<boolean>(HOLD_STATUS)
  const asked = await until('the status question to the restarted engine', 60_000, () => acdev.page<string | null>(`globalThis.__e2eStatus?.key ?? null`))
  const second = workerPid()
  execSync(`kill -STOP ${second}`)
  acdev.page<boolean>(`(globalThis.__e2eStatus.release(), true)`)
  await sleep(400)
  execSync(`kill -9 ${second}`)
  const notice = await until('the notice of the second recovery', 60_000, () => {
    const text = acdev.page<string | null>(NOTICE)
    return text?.startsWith('The image engine restarted') && /“Fill[^”]*”/.test(text) ? text : null
  }, 100)
  acdev.shot(join(shots, 'twice-red-fill.png'))
  await sleep(3500)
  const after = pixel(10, 10)
  check('the status question was about the held fill', asked === held.key, `${asked} vs ${held.key}`)
  check('the second recovery says the fill was applied again', /“Fill[^”]*” was applied again/.test(notice), notice)
  check('only red changed, once', white.join() === '255,255,255,255' && after.join() === '0,255,255,255', `before ${white.join()}, after ${after.join()}`)
}

async function unreadable(): Promise<void> {
  acdev.requireScreen()
  // The startup notice fades; the status bar keeps it.
  const notice = await until('the unreadable folder notice', 60_000, () => {
    const text = acdev.page<string | null>(`document.querySelector('.status-bar')?.textContent ?? null`)
    return text?.includes('The recovery folder cannot be read') ? text : null
  }, 100)
  acdev.shot(join(shots, 'unreadable-folder.png'))
  const listed = acdev.page<{ reply: { result: { journals: unknown[]; health: { status: string; directory?: string } } } }>(`(async () => (${RPC})('journal.list', {}))()`)
  check('the notice says the folder cannot be read', notice.includes('no document can be created or opened'), notice)
  check('the worker lists nothing and says why', listed.reply.result.journals.length === 0 && (listed.reply.result.health.directory ?? '') !== '', JSON.stringify(listed.reply.result.health))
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
  writeFileSync(join(dir, `${label}-doc.txt`), `${id}\n${ui.title()}\n`)
  console.log(`prepared ${id} “${ui.title()}”; stop the session, then run --phase ${label === 'legacy' ? 'make-legacy' : 'corrupt'}`)
}

interface Layout {
  readonly file: string
  readonly generation: number
  readonly json: { readonly journal: string; readonly document?: string; readonly logs: readonly { readonly name: string; readonly pack: string }[]; readonly packs: readonly string[] }
}

function frames(bytes: Buffer): { start: number; json: string }[] {
  const out: { start: number; json: string }[] = []
  let pos = 0
  while (pos < bytes.length) {
    const end = bytes.indexOf(0x0a, pos)
    if (end < 0) break
    const line = bytes.subarray(pos, end).toString('utf8')
    const m = /^R1 (\d+) [0-9a-f]{8} /.exec(line)
    if (!m) break
    out.push({ start: pos, json: line.slice(m[0].length) })
    pos = end + 1
  }
  return out
}

function layoutOf(journal: string, id: string): Layout {
  let best: Layout | null = null
  for (const file of readdirSync(journal)) {
    const m = /^([0-9a-f]{32})\.(\d+)\.jman$/.exec(file)
    if (!m) continue
    const [frame] = frames(readFileSync(join(journal, file)))
    if (!frame) continue
    const json = JSON.parse(frame.json) as Layout['json']
    if (json.document !== id) continue
    if (!best || Number(m[2]) > best.generation) best = { file, generation: Number(m[2]), json }
  }
  if (!best) throw new Error(`no layout names ${id} in ${journal}: ${readdirSync(journal).join(' ')}`)
  return best
}

function corrupt(): void {
  const [id] = readFileSync(join(dir, `${label}-doc.txt`), 'utf8').split('\n')
  const journal = join(dataDir, 'journal')
  const layout = layoutOf(journal, id!)
  const log = layout.json.logs.at(-1)!.name
  const bytes = readFileSync(join(journal, log))
  const records = frames(bytes).filter((f) => !f.json.startsWith('{"base_revision"') && !f.json.includes('"kind":"header"'))
  if (records.length < 4) throw new Error(`${log} has ${records.length} records; prepare more edits`)
  const victim = records[2]!.start
  const at = bytes.indexOf(0x7b, victim) + 2
  bytes[at] = bytes[at]! ^ 0x01
  writeFileSync(join(journal, log), bytes)
  writeFileSync(join(journal, 'leftover.tmp'), Buffer.alloc(4096, 1))
  writeFileSync(join(journal, `${log}.cut-${victim}`), bytes.subarray(victim))
  console.log(`flipped byte ${at} in record 3 of ${records.length} of ${log}; left leftover.tmp and ${log}.cut-${victim}`)
}

function makeLegacy(): void {
  const [id] = readFileSync(join(dir, `${label}-doc.txt`), 'utf8').split('\n')
  const journal = join(dataDir, 'journal')
  const layout = layoutOf(journal, id!)
  const wal: Buffer[] = []
  const pack: Buffer[] = []
  for (const l of layout.json.logs) {
    const bytes = readFileSync(join(journal, l.name))
    for (const f of frames(bytes)) {
      if (f.json.includes('"kind":"header"')) continue
      const end = bytes.indexOf(0x0a, f.start)
      wal.push(bytes.subarray(f.start, end + 1))
    }
    if (l.pack) pack.push(readFileSync(join(journal, l.pack)))
  }
  for (const p of layout.json.packs) pack.push(readFileSync(join(journal, p)))
  for (const file of readdirSync(journal)) if (file.startsWith(layout.json.journal)) rmSync(join(journal, file))
  writeFileSync(join(journal, `${id}.wal`), Buffer.concat(wal))
  writeFileSync(join(journal, `${id}.pack`), Buffer.concat(pack))
  console.log(`rewrote ${layout.json.journal} as ${id}.wal (${wal.length} records) and ${id}.pack`)
}

function dialogText(name: string): string {
  return acdev.page<string>(`document.querySelector('[aria-modal="true"][aria-label=${JSON.stringify(name)}]')?.textContent ?? ''`)
}

async function button(text: string): Promise<void> {
  await ui.clickText('[aria-modal="true"] button', text)
}

async function damaged(): Promise<void> {
  acdev.requireScreen()
  const [, name] = readFileSync(join(dir, `${label}-doc.txt`), 'utf8').split('\n')
  const stem = (name ?? '').replace(/ @.*$/, '').replace(/\*$/, '').trim()
  await until('the Recover Documents dialog', 60_000, () => (ui.recoverShown() ? true : null))
  await sleep(500)
  acdev.shot(join(shots, 'damaged-1-dialog.png'))
  const dialog = dialogText('Recover Documents')
  check('the Recover dialog says where the journal stopped', dialog.includes(`“${stem}” stopped at revision`) && dialog.includes('Later edits may still exist; original recovery files were kept.'), dialog)
  check('the Recover dialog says two unused recovery files were kept', dialog.includes('2 recovery files that no open or listed document uses were kept'), dialog)
  await button('Clean Up…')
  await until('the Recovery Files dialog', 10_000, () => (acdev.modal() === 'Recovery Files' ? true : null))
  await sleep(400)
  acdev.shot(join(shots, 'cleanup-1-before.png'))
  const listing = dialogText('Recovery Files')
  check('Recovery Files lists the temporary file and the cut copy with sizes', listing.includes('leftover.tmp · 4\u00a0KiB · unfinished write') && listing.includes('copy of a cut recovery file') && listing.includes('2 of 2 chosen'), listing)
  await button('Delete…')
  await sleep(400)
  acdev.shot(join(shots, 'cleanup-2-confirm.png'))
  const confirm = acdev.page<string>(`document.querySelector('[aria-modal="true"]')?.textContent ?? ''`)
  check('deleting asks for confirmation first', confirm.includes('Delete 2 recovery files') && confirm.includes('cannot be undone'), confirm)
  await button('Delete')
  const removed = await until('the cleanup notice', 20_000, () => {
    const text = acdev.page<string | null>(NOTICE)
    return text?.includes('Removed') ? text : null
  }, 100)
  check('the notice says what was removed', removed.includes('Removed 2 recovery files'), removed)
  await until('the Recover Documents dialog again', 10_000, () => (ui.recoverShown() ? true : null))
  await sleep(400)
  acdev.shot(join(shots, 'cleanup-3-after.png'))
  const again = dialogText('Recover Documents')
  check('the Recover dialog no longer reports kept files', !again.includes('no open or listed document uses') && !again.includes('Clean Up…'), again)
  await button('Recover')
  const notice = await until('the recovered-with-damage notice', 60_000, () => {
    const text = acdev.page<string | null>(NOTICE)
    return text?.includes('stopped at revision') ? text : null
  }, 100)
  await sleep(300)
  acdev.shot(join(shots, 'damaged-2-recovered.png'))
  check('the notice names the document and the last good revision', notice.includes(`“${stem}”`) && /stopped at revision \d+\. Later edits may still exist; original recovery files were kept\./.test(notice), notice)
}

async function after(): Promise<void> {
  acdev.requireScreen()
  await until('the Recover Documents dialog', 60_000, () => (ui.recoverShown() ? true : null))
  await sleep(500)
  const dialog = dialogText('Recover Documents')
  check('the removed files are not reported after a restart', !dialog.includes('recovery file that') && !dialog.includes('recovery files that'), dialog)
  await ui.dismissRecover()
  await ui.menu('Edit', 'Purge', 'Recovery Files…')
  await until('the Recovery Files dialog', 10_000, () => (acdev.modal() === 'Recovery Files' ? true : null))
  await sleep(400)
  acdev.shot(join(shots, 'cleanup-4-after-restart.png'))
  const listing = dialogText('Recovery Files')
  check('Recovery Files lists nothing', listing.includes('No recovery files are kept'), listing)
  acdev.press('Escape')
}

async function legacy(): Promise<void> {
  acdev.requireScreen()
  const [id, name] = readFileSync(join(dir, `${label}-doc.txt`), 'utf8').split('\n')
  const stem = (name ?? '').replace(/ @.*$/, '').replace(/\*$/, '').trim()
  await until('the Recover Documents dialog', 60_000, () => (ui.recoverShown() ? true : null))
  await sleep(500)
  acdev.shot(join(shots, 'legacy-1-dialog.png'))
  const dialog = dialogText('Recover Documents')
  check('the older journal is listed under its document', dialog.includes(stem) && dialog.includes('from an older version') && !dialog.includes('stopped at'), dialog)
  const before = ui.tabs()
  await button('Recover')
  await until('the recovered tab', 30_000, () => (ui.tabs() === before + 1 ? true : null))
  await sleep(1500)
  acdev.shot(join(shots, 'legacy-2-recovered.png'))
  check('every layer came back', ui.layers().length === 5, ui.layers().join(', '))
  const listed = acdev.page<{ reply: { result: { journals: { journal_id: string }[] } } }>(`(async () => (${RPC})('journal.list', {}))()`)
  check('the adopted journal now belongs to the open document', !listed.reply.result.journals.some((j) => j.journal_id === id), JSON.stringify(listed.reply.result.journals))
}

async function alias(): Promise<void> {
  acdev.requireScreen()
  await ui.settle()
  await newDocument()
  acdev.press('j', 'Meta')
  await sleep(800)
  const old = acdev.page<string>(`document.querySelector('.doc-tab.active')?.getAttribute('data-document-id') ?? ''`)
  execSync(`kill -9 ${workerPid()}`)
  await sleep(300)
  acdev.press('j', 'Meta')
  await until('the restart notice', 60_000, () => (acdev.page<string | null>(NOTICE)?.startsWith('The image engine restarted') ? true : null), 100)
  await sleep(3500)
  const now = acdev.page<string>(`document.querySelector('.doc-tab.active')?.getAttribute('data-document-id') ?? ''`)
  const asked = acdev.page<{ reply: { ok: boolean; result?: { document_id: string; recovery: Record<string, unknown> } } }>(`(async () => (${RPC})('document.recover', { journal_id: ${JSON.stringify(old)} }))()`)
  check('the page recovered the document under a new id', now !== '' && now !== old, `${old} -> ${now}`)
  check('the old id points to the open document', asked.reply.ok && asked.reply.result?.document_id === now && asked.reply.result.recovery.already_open === true, JSON.stringify(asked.reply))
  writeFileSync(join(dir, 'alias-doc.txt'), `${old}\n${now}\n${ui.title()}\n`)
  acdev.shot(join(shots, 'alias-1-recovered.png'))
}

async function aliasAfter(): Promise<void> {
  acdev.requireScreen()
  const [old, now] = readFileSync(join(dir, 'alias-doc.txt'), 'utf8').split('\n')
  await until('the Recover Documents dialog', 60_000, () => (ui.recoverShown() ? true : null))
  await sleep(500)
  const listed = acdev.page<{ reply: { result: { journals: { journal_id: string }[] } } }>(`(async () => (${RPC})('journal.list', {}))()`)
  const ids = listed.reply.result.journals.map((j) => j.journal_id)
  check('the recovered journal is listed once, under its new id', ids.includes(now!) && !ids.includes(old!), ids.join(', '))
  const before = ui.tabs()
  await button('Recover')
  await until('the recovered tabs', 30_000, () => (ui.tabs() >= before + 1 ? true : null))
  await sleep(1500)
  const asked = acdev.page<{ reply: { ok: boolean; result?: { document_id: string; recovery: Record<string, unknown> } } }>(`(async () => (${RPC})('document.recover', { journal_id: ${JSON.stringify(old)} }))()`)
  acdev.shot(join(shots, 'alias-2-after-restart.png'))
  const open = acdev.page<string>(`document.querySelector('.doc-tab.active')?.getAttribute('data-document-id') ?? ''`)
  const got = asked.reply.result
  check('after a restart the old id still points to the same document', asked.reply.ok && open !== '' && got?.document_id === open && got.recovery.renamed_to === open && got.recovery.already_open === true, `${old} -> ${now} -> ${open}: ${JSON.stringify(got?.recovery ?? asked.reply)}`)
}

if (phase === 'lost') await lost()
else if (phase === 'keys') await keys()
else if (phase === 'twice') await twice()
else if (phase === 'unreadable') await unreadable()
else if (phase === 'prepare') await prepare()
else if (phase === 'corrupt') corrupt()
else if (phase === 'make-legacy') makeLegacy()
else if (phase === 'damaged') await damaged()
else if (phase === 'after') await after()
else if (phase === 'legacy') await legacy()
else if (phase === 'alias') await alias()
else await aliasAfter()
const failed = results.filter((r) => !r.ok)
if (results.length > 0) console.log(`${results.length - failed.length}/${results.length} checks passed`)
process.exit(failed.length === 0 ? 0 : 1)
