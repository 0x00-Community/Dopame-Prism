import { mkdirSync } from 'node:fs'
import { join, resolve } from 'node:path'
import { Acdev, clickEvents, sleep, until } from './lib/acdev.ts'
import { EditorUi } from './lib/ui.ts'

const args = process.argv.slice(2)
const flag = (name: string) => args.includes(name)
const value = (name: string, fallback: string) => {
  const at = args.indexOf(name)
  return at >= 0 && args[at + 1] ? args[at + 1]! : fallback
}
const out = resolve(value('--out', 'photomerge-shots'))
const layout = value('--layout', 'Auto')
const tag = value('--tag', layout.toLowerCase())
const cancelAfter = Number(value('--cancel-after', '0'))
const files = args.filter((a, i) => !a.startsWith('--') && !['--out', '--layout', '--tag', '--cancel-after'].includes(args[i - 1] ?? '')).map((f) => resolve(f))
if (files.length < 2) {
  console.error('usage: bun e2e/photomerge.ts [--out dir] [--layout Auto|Perspective|...] [--tag name] [--no-blend] [--vignette] [--distortion] [--fill] [--mask] [--cancel-after ms] a.png b.png ...')
  process.exit(2)
}
mkdirSync(out, { recursive: true })

const acdev = new Acdev(null)
const ui = new EditorUi(acdev)
const shot = (name: string) => {
  const file = join(out, `${tag}-${name}.png`)
  acdev.shot(file)
  console.log(`shot ${file}`)
}
const checked = (label: string) =>
  acdev.page<boolean>(`[...document.querySelectorAll('[role=dialog] [role=checkbox]')].find((e) => e.textContent.trim().endsWith(${JSON.stringify(label)}))?.getAttribute('aria-checked') === 'true'`)

async function setCheck(label: string, on: boolean): Promise<void> {
  if (checked(label) !== on) await ui.clickText('[role=dialog] [role=checkbox]', `${on ? '' : '✓'}${label}`)
  if (checked(label) !== on) throw new Error(`cannot set ${label}`)
}

await ui.dismissRecover()
const tabs = ui.tabs()
await ui.menu('File', 'Automate', 'Photomerge…')
await until('the Photomerge dialog', 10_000, () => acdev.modal() === 'Photomerge')
await ui.clickText('[role=dialog] [role=radio]', layout)
acdev.choose('open', ...files)
await ui.clickText('.photomerge-file-buttons button', 'Browse…')
await until('the source list', 30_000, () => acdev.page<number>(`document.querySelectorAll('.photomerge-file').length`) === files.length)
await setCheck('Blend Images Together', !flag('--no-blend'))
await setCheck('Vignette Removal', flag('--vignette'))
await setCheck('Geometric Distortion Correction', flag('--distortion'))
await setCheck('Content-Aware Fill Transparent Areas', flag('--fill'))
shot('dialog')
const t0 = performance.now()
await ui.clickText('[role=dialog] button', 'OK')
if (cancelAfter > 0) {
  await until('the Photomerge job to report progress', 120_000, () => /Esc cancels/.test(ui.status()), 50)
  await sleep(cancelAfter)
  acdev.press('Escape')
  console.log(`  pressed Esc ${((performance.now() - t0) / 1000).toFixed(1)} s after OK`)
}
const seen = new Set<string>()
const done = await until('Photomerge to finish', 600_000, () => {
  const s = ui.status()
  if (s.startsWith('Photomerge:') && !seen.has(s.replace(/\d+ %.*/, ''))) {
    seen.add(s.replace(/\d+ %.*/, ''))
    console.log(`  ${((performance.now() - t0) / 1000).toFixed(1)} s ${s}`)
  }
  return /Photomerge: \d+ of \d+ images/.test(s) || /Cancelled|refus|fail/i.test(s) ? s : null
}, 100)
console.log(`done in ${((performance.now() - t0) / 1000).toFixed(1)} s: ${done}`)
if (ui.tabs() <= tabs) throw new Error('no new document')
await sleep(1500)
shot('result')
if (flag('--mask')) {
  const thumb = () => {
    const all = acdev.page<[number, number][]>(`[...document.querySelectorAll('.mask-thumb')].map((e) => { const r = e.getBoundingClientRect(); return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)] })`)
    const xy = all[Math.min(1, all.length - 1)]
    if (!xy) throw new Error('no layer masks')
    return xy
  }
  const optionClick = () => {
    const xy = thumb()
    acdev.input([{ type: 'keydown', key: 'Alt' }, ...clickEvents(xy[0], xy[1]), { type: 'keyup', key: 'Alt' }])
  }
  optionClick()
  await sleep(1500)
  shot('mask')
  optionClick()
  await sleep(800)
}
