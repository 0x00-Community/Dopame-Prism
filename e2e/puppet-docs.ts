import { mkdirSync, writeFileSync } from 'node:fs'
import { join, resolve } from 'node:path'
import { encodePng } from '../tools/lib/png.ts'
import { Acdev, ROOT, sleep, until } from './lib/acdev.ts'
import { EditorUi } from './lib/ui.ts'

const SIZE = 400
const args = process.argv.slice(2)
const value = (name: string, fallback: string) => {
  const at = args.indexOf(name)
  return at >= 0 && args[at + 1] ? args[at + 1]! : fallback
}
const out = resolve(value('--out', join(ROOT, 'puppet-docs-out')))
const tag = value('--tag', 'run')
mkdirSync(out, { recursive: true })

const acdev = new Acdev(args.includes('--session') ? value('--session', '') : null)
const ui = new EditorUi(acdev)
const shot = (name: string) => {
  const file = join(out, `${tag}-${name}.png`)
  acdev.shot(file)
  console.log(`shot ${file}`)
}

function source(): string {
  const rgba = new Uint8Array(SIZE * SIZE * 4)
  for (let y = 140; y < 260; y++) {
    for (let x = 40; x < 160; x++) rgba.set([220, 40, 40, 255], (y * SIZE + x) * 4)
  }
  const file = join(out, 'puppet-source.png')
  writeFileSync(file, encodePng(rgba, SIZE, SIZE, 4))
  return file
}

const LAYER_SHA = `(async () => {
  const call = async (method, payload) => {
    const json = new TextEncoder().encode(JSON.stringify({ protocol_version: '1.0', request_id: 'e2e-' + Math.random(), method, trace_id: 'e2e', payload }))
    const body = new Uint8Array(4 + json.byteLength)
    new DataView(body.buffer).setUint32(0, json.byteLength, true)
    body.set(json, 4)
    const buf = new Uint8Array(await (await fetch('/rpc', { method: 'POST', body, headers: { 'content-type': 'application/x-dopame-frame' } })).arrayBuffer())
    const n = new DataView(buf.buffer).getUint32(0, true)
    return { reply: JSON.parse(new TextDecoder().decode(buf.subarray(4, 4 + n))), bin: buf.slice(4 + n) }
  }
  const doc = document.querySelector('.doc-tab.active')?.getAttribute('data-document-id')
  const layer = document.querySelector('[data-layer-id]')?.getAttribute('data-layer-id')
  const { reply, bin } = await call('layer.read', { document_id: doc, layer_id: layer, rect: { x: 0, y: 0, w: ${SIZE}, h: ${SIZE} } })
  const hex = [...new Uint8Array(await crypto.subtle.digest('SHA-256', bin))].map((b) => b.toString(16).padStart(2, '0')).join('')
  return { doc, layer, ok: reply.ok, sha256: hex }
})()`

function docPoint(px: number, py: number): [number, number] {
  const [x, y, w, h] = ui.view()
  const zoom = Number(/@ (\d+(?:\.\d+)?)%/.exec(ui.title())?.[1] ?? 'NaN') / 100
  return [Math.round(x + w / 2 + (px - SIZE / 2) * zoom), Math.round(y + h / 2 + (py - SIZE / 2) * zoom)]
}

async function tab(prefix: string): Promise<void> {
  await ui.clickText('.doc-tab .doc-tab-title', prefix)
  await until(`tab ${prefix}`, 5_000, () => ui.title().startsWith(prefix))
  await sleep(600)
}

async function run(): Promise<void> {
  acdev.requireScreen()
  await ui.settle()
  await ui.dismissRecover()
  const file = source()
  const before = ui.tabs()
  acdev.choose('open', file)
  acdev.press('o', 'Meta')
  await until('the source to open', 30_000, () => ui.tabs() > before)
  await sleep(1000)
  const original = ui.title()
  if (args.includes('--solo')) {
    await ui.menu('Edit', 'Puppet Warp')
    await sleep(1500)
    shot('solo-puppet')
    await warp('solo')
    return
  }
  await ui.menu('Image', 'Duplicate…')
  await until('the duplicate', 10_000, () => ui.tabs() > before + 1)
  await sleep(2000)
  await ui.menu('Image', 'Image Rotation', 'Flip Canvas Horizontal')
  await sleep(1200)
  const duplicate = ui.title()
  console.log(`documents: ${original} and ${duplicate}`)
  await tab(original)
  await ui.menu('Edit', 'Puppet Warp')
  await sleep(1500)
  shot('1-original-puppet')
  await tab(duplicate)
  await ui.menu('Edit', 'Puppet Warp')
  await sleep(1500)
  shot('2-duplicate-puppet')
  acdev.press('Escape')
  await sleep(500)
  await tab(original)
  await sleep(1000)
  shot('3-original-back')
  await warp('4-original')
}

async function warp(name: string): Promise<void> {
  const pin = docPoint(100, 200)
  acdev.click(...pin)
  await sleep(400)
  acdev.drag([pin, [pin[0] + 20, pin[1] - 30], [pin[0] + 40, pin[1] - 60]])
  await sleep(800)
  shot(`${name}-pinned`)
  acdev.press('Enter')
  await sleep(2500)
  shot(`${name}-committed`)
  console.log(`status: ${ui.status()}`)
  console.log(`layer.read ${JSON.stringify(acdev.page<unknown>(LAYER_SHA))}`)
}

await run()
