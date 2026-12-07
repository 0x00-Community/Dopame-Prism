import { existsSync, mkdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { pam16, WorkerSession } from '../tools/lib/exportMatrix.ts'
import { probeFile } from '../tools/lib/fileProbe.ts'
import { encodePng } from '../tools/lib/png.ts'
import { builtWorker, WorkerClient } from '../tools/lib/worker.ts'
import { Acdev, sleep, until } from './lib/acdev.ts'
import { TAB_TEXTS } from './lib/dom.ts'
import { EditorUi } from './lib/ui.ts'

function usage(): never {
  console.error('usage: bun e2e/export-depth.ts --session <acdev dev pid> --dir <scratch folder>')
  console.error('Opens a 16-bit Display P3 PNG in a running acdev dev, checks what Export As, Export As JPEG, Save a Copy and Quick Export')
  console.error('say before writing and what they write,')
  console.error('reopens the 16-bit P3 export, and saves screenshots of the dialogs and of both documents with the Info panel.')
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
const ui = new EditorUi(acdev)
const shots = join(dir, 'shots')
mkdirSync(shots, { recursive: true })
const failures: string[] = []
const expect = (ok: boolean, what: string) => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`)
  if (!ok) failures.push(what)
}

const W = 1200
const H = 800

async function source(file: string): Promise<void> {
  const binary = builtWorker()
  if (!binary) throw new Error('no built worker')
  const worker = new WorkerClient(binary, { tempPrefix: 'dopame-export-depth-', sessionId: 'e2e', stderr: 'ignore', timeoutMs: 60000 })
  try {
    await worker.call('session.handshake', { client: 'export-depth', protocol_versions: ['1.0'] })
    const s = new WorkerSession(worker)
    const px = new Uint16Array(W * H * 4)
    for (let y = 0; y < H; y++) {
      for (let x = 0; x < W; x++) {
        const u = x / (W - 1)
        const v = y / (H - 1)
        px.set([Math.round(65535 * u), Math.round(65535 * (0.15 + 0.7 * v)), Math.round(65535 * (1 - u) * (1 - v)), 65535], (y * W + x) * 4)
      }
    }
    const doc = await s.open(pam16(W, H, px))
    await s.commit(doc, [{ op: 'image.assign_profile', args: { profile: 'display-p3' } }])
    writeFileSync(file, (await s.export(doc.id, { format: 'png', convert_srgb: false, embed_profile: true })).bytes)
  } finally {
    worker.close(true)
  }
}

const tabs = (): string[] => acdev.page<string[]>(TAB_TEXTS)
const modalText = (): string => acdev.page<string>(`document.querySelector('[aria-modal="true"]')?.textContent ?? ''`)
const outcome = (): { text: string; narrowed: boolean } | null =>
  acdev.page(`(() => {
    const e = document.querySelector('[data-testid="export-outcome"]')
    return e ? { text: e.textContent, narrowed: e.classList.contains('export-narrowed') } : null
  })()`)
const infoText = (): string => acdev.page<string>(`document.querySelector('[data-panel="info"]')?.textContent ?? ''`)

async function open(file: string): Promise<void> {
  const n = tabs().length
  acdev.choose('open', file)
  acdev.press('o', 'Meta')
  await until(`${file} to open`, 60_000, () => {
    if (acdev.modal() === 'Embedded Profile Mismatch') acdev.press('Enter')
    return tabs().length === n + 1 ? true : null
  })
  await sleep(800)
  if (acdev.modal()?.endsWith('Compatibility')) {
    acdev.press('Escape')
    await until('the open report to close', 10_000, () => (acdev.modal() === null ? true : null))
  }
}

async function exportLine(from: number, name: string): Promise<string> {
  const want = `[export] wrote ${name}`
  const line = await until(want, 60_000, () => acdev.consoleLines(from + 1).find((l) => l.text.startsWith(want)) ?? null)
  return line.text
}

async function hoverCanvas(): Promise<void> {
  const [x, y, w, h] = ui.view()
  acdev.input([{ type: 'move', x: x + Math.round(w * 0.3), y: y + Math.round(h * 0.4) }])
  await sleep(300)
  acdev.input([{ type: 'move', x: x + Math.round(w * 0.3) + 1, y: y + Math.round(h * 0.4) }])
  await until('the Info panel to show a sample', 10_000, () => (/R:\s*\d/.test(infoText()) ? true : null))
}

function sideBySide(a: string, b: string, out: string): void {
  const left = probeFile('png', new Uint8Array(readFileSync(a)))
  const right = probeFile('png', new Uint8Array(readFileSync(b)))
  const lanes = (f: typeof left) => (f.channels === 'RGBA' ? 4 : 3)
  const h = Math.max(left.height, right.height)
  const w = left.width + right.width + 8
  const px = new Uint8Array(w * h * 3).fill(40)
  for (const [f, x0] of [[left, 0], [right, left.width + 8]] as const) {
    const n = lanes(f)
    for (let y = 0; y < f.height; y++) {
      for (let x = 0; x < f.width; x++) {
        for (let c = 0; c < 3; c++) px[(y * w + x0 + x) * 3 + c] = f.samples![(y * f.width + x) * n + c]!
      }
    }
  }
  writeFileSync(out, encodePng(px, w, h, 3))
}

await ui.settle()
for (const name of ['gradient-p3-16.png', 'gradient-p3-16-export.png', 'gradient-p3-16.jpg', 'gradient-quick.png']) rmSync(join(dir, name), { force: true })
const original = join(dir, 'gradient-p3-16.png')
await source(original)
const sourceFile = probeFile('png', new Uint8Array(readFileSync(original)))
const sourceTag = `${sourceFile.bits}, ${sourceFile.icc?.name}`
expect(sourceFile.bits === 16 && sourceFile.icc?.name === 'Display P3', `source is a 16-bit PNG tagged Display P3 (${sourceTag})`)
await open(original)
if (!acdev.page<boolean>(`!!document.querySelector('[data-panel="info"]')`)) await ui.menu('Window', 'Info')
await hoverCanvas()
expect(/RGB\/16 · Display P3/.test(infoText()) && /16-bit \(0–65535\)/.test(infoText()), `Info panel names the depth and profile: ${infoText()}`)
acdev.shot(join(shots, '1-original-info.png'))

await ui.menu('File', 'Export As…')
await until('the Export As dialog', 10_000, () => outcome())
const png = outcome()!
const pngSays = png.text.startsWith('16 bits per channel') && png.text.includes('Display P3 converted to sRGB')
expect(!png.narrowed && pngSays, `Export As PNG says before exporting: ${png.text}`)
acdev.shot(join(shots, '2-export-as-png.png'))
await ui.clickText('[role=combobox]', 'PNG')
await ui.clickText('[role=option]', 'JPG')
const jpg = await until('the JPG outcome', 5_000, () => (outcome()?.text.startsWith('8 bits') ? outcome() : null))
expect(jpg.narrowed && jpg.text.includes('the document has 16; the format holds 8'), `Export As JPG warns before exporting: ${jpg.text}`)
acdev.shot(join(shots, '3-export-as-jpg.png'))
await ui.clickText('[role=combobox]', 'JPG')
await ui.clickText('[role=option]', 'PNG')
await ui.clickText('[role=checkbox] span', 'Convert to sRGB')
const kept = await until('the PNG outcome without conversion', 5_000, () => (outcome()?.text.includes('Display P3 embedded') ? outcome() : null))
expect(kept.text === '16 bits per channel · Display P3 embedded', `Export As PNG without conversion: ${kept.text}`)
const p3Out = join(dir, 'gradient-p3-16-export.png')
let from = acdev.lastSeq()
acdev.choose('save', p3Out)
await ui.clickText('button', 'Export')
const p3Line = await exportLine(from, 'gradient-p3-16-export.png')
expect(p3Line.endsWith('16-bit RGBA, Display P3'), `Export As receipt: ${p3Line}`)
const p3File = probeFile('png', new Uint8Array(readFileSync(p3Out)))
expect(p3File.bits === 16 && p3File.icc?.name === 'Display P3', `the written PNG has IHDR depth ${p3File.bits} and iCCP ${p3File.icc?.name}`)

const jpegOut = join(dir, 'gradient-p3-16.jpg')
from = acdev.lastSeq()
acdev.choose('save', jpegOut)
await ui.menu('File', 'Export As JPEG…')
await until('the precheck before the JPEG write', 30_000, () => (acdev.modal()?.startsWith('Before saving ') ? true : null))
const asked = modalText()
const listed = asked.includes('16 bits per channel saved as 8 (the format holds 8)') && asked.includes('Nothing has been written yet')
expect(listed, 'the precheck lists the narrowing before writing')
const jpegBytes = (): number => (existsSync(jpegOut) ? statSync(jpegOut).size : 0)
expect(!existsSync(jpegOut), `no file exists while the precheck is open (${existsSync(jpegOut) ? `${jpegBytes()} bytes` : 'none'}; since O44 the save picker makes the file on the first write)`)
acdev.shot(join(shots, '4-precheck-jpeg.png'))
await ui.clickText('button', 'Cancel')
await sleep(800)
expect(!existsSync(jpegOut), `Cancel leaves no file (${existsSync(jpegOut) ? `${jpegBytes()} bytes` : 'none'})`)

await ui.menu('File', 'Save a Copy…')
await until('the Save a Copy dialog', 10_000, () => outcome())
const psd = outcome()!
expect(!psd.narrowed && psd.text === 'Writes 16 bits per channel · Display P3 embedded.', `Save a Copy as PSD says: ${psd.text}`)
await ui.clickText('[role=combobox]', 'Photoshop (*.PSD)')
await ui.clickText('[role=option]', 'JPEG (*.JPG)')
const copyJpeg = await until('the JPEG outcome in Save a Copy', 5_000, () => (outcome()?.text.startsWith('Writes 8 bits') ? outcome() : null))
expect(copyJpeg.narrowed && copyJpeg.text.includes('the document has 16; the format holds 8'), `Save a Copy as JPEG warns: ${copyJpeg.text}`)
acdev.shot(join(shots, '7-save-copy-jpeg.png'))
acdev.press('Escape')
await until('Save a Copy to close', 10_000, () => (acdev.modal() === null ? true : null))

const quickOut = join(dir, 'gradient-quick.png')
from = acdev.lastSeq()
acdev.choose('save', quickOut)
await ui.menu('File', 'Quick Export as PNG…')
const quickLine = await exportLine(from, 'gradient-quick.png')
const quick = probeFile('png', new Uint8Array(readFileSync(quickOut)))
const quickReceipt = quickLine.endsWith('16-bit RGBA, sRGB IEC61966-2.1 converted from Display P3')
const quickOk = quick.bits === 16 && quick.icc?.name?.startsWith('sRGB') === true && quickReceipt
expect(quickOk, `Quick Export: IHDR ${quick.bits}, iCCP ${quick.icc?.name}; ${quickLine}`)

await open(p3Out)
await hoverCanvas()
expect(/RGB\/16 · Display P3/.test(infoText()), `the reopened export: ${infoText()}`)
acdev.shot(join(shots, '5-reopened-info.png'))
sideBySide(join(shots, '1-original-info.png'), join(shots, '5-reopened-info.png'), join(shots, '6-side-by-side.png'))

console.log(failures.length ? `export-depth: ${failures.length} failed` : 'export-depth: all checks passed')
process.exit(failures.length ? 1 : 0)
