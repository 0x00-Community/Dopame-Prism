import { spawnSync } from 'node:child_process'

type A11yNode = { role: string; name: string; states: string[]; ref: string; tag: string }

const cli = process.env.ACDEV_CLI ?? '/Users/guzhengcheng/work_space/dopame/build/acdev-o22'
const session = process.env.ACDEV_SESSION ? ['--session', process.env.ACDEV_SESSION] : []
const WEB = process.env.ACDEV_WEB ?? 'dopame-prism'
let failures = 0

function run(args: string[]): string {
  const out = spawnSync(cli, [...args.slice(0, 1), ...session, ...args.slice(1)], { encoding: 'utf8' })
  return (out.stdout ?? '') + (out.stderr ?? '')
}

function query(selector: string): A11yNode[] {
  const nodes: A11yNode[] = []
  for (const line of run(['query', selector]).split('\n')) {
    const m = /^- ([a-z]+)(?: "((?:[^"\\]|\\.)*)")?(?::[^[]*)?((?: \[[^\]]+\])*) <(\w+)>/.exec(line.trim())
    if (!m) continue
    const marks = [...(m[3] ?? '').matchAll(/\[([^\]]+)\]/g)].map((x) => x[1]!)
    const ref = marks.find((x) => /^w\d+\.\d+$/.test(x)) ?? ''
    nodes.push({ role: m[1]!, name: m[2] ?? '', states: marks.filter((x) => x !== ref), ref, tag: m[4]! })
  }
  return nodes
}

function check(label: string, ok: boolean, detail = ''): void {
  if (!ok) failures++
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${label}${detail ? ` — ${detail}` : ''}`)
}

function keys(key: string, ...mods: string[]): void {
  const events = [...mods.map((m) => ({ type: 'keydown', key: m })), { type: 'keydown', key }, { type: 'keyup', key }, ...mods.map((m) => ({ type: 'keyup', key: m }))]
  run(['input', WEB, JSON.stringify(events)])
}

const sleep = (ms: number) => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms)
const glyph = /[-⌘⌥⇧⌃▸✓]/

keys('Escape')
keys('Escape')
sleep(200)
const menubar = query('[role=menubar] > .menu-root > [role=menuitem]')
check('menu bar lists File … Help as menu items', ['File', 'Edit', 'Image', 'Layer', 'Select', 'Filter', 'View', 'Window', 'Help'].every((n) => menubar.some((x) => x.name === n)), menubar.map((x) => x.name).join(','))
const fileMenu = menubar.find((x) => x.name === 'File')
if (fileMenu) {
  run(['act', fileMenu.ref, 'click'])
  sleep(400)
  const items = query('[role=menu] [role=menuitem], [role=menu] [role=menuitemcheckbox]')
  check('an open menu lists its items with plain names', items.length > 5 && items.every((x) => !glyph.test(x.name)), items.slice(0, 4).map((x) => x.name).join(','))
  keys('Escape')
  sleep(200)
}

const tools = query('[role=toolbar][aria-label=Tools] button')
check('the toolbar lists the tools by name', ['Move Tool', 'Brush Tool', 'Eraser Tool', 'Horizontal Type Tool'].every((n) => tools.some((x) => x.name === n)), `${tools.length} buttons`)
keys('b')
sleep(300)
const brush = query('[role=toolbar] button[aria-pressed=true]')
check('the active tool is pressed', brush.length === 1 && brush[0]!.name === 'Brush Tool', brush.map((x) => x.name).join(','))

keys('n', 'Meta')
sleep(800)
const create = query('.dialog button').find((x) => x.name === 'Create')
const dialog = query('[role=dialog]')
check('the New Document dialog is a named dialog', dialog.length === 1 && dialog[0]!.name === 'New Document', dialog.map((x) => x.name).join(','))
const width = query('[role=dialog] input').filter((x) => x.name === 'Width')
check('its number fields carry their labels', width.length === 1, query('[role=dialog] input').map((x) => x.name).join(','))
if (create) run(['act', create.ref, 'click'])
sleep(1500)
keys('n', 'Meta', 'Shift')
sleep(800)
keys('Enter')
sleep(1200)
keys('n', 'Meta', 'Shift')
sleep(800)
keys('Enter')
sleep(1200)

const region = query('[role=region][aria-label=Layers]')
check('the Layers panel is a region named Layers', region.length === 1)
const options = () => query('[role=listbox][aria-label=Layers] [role=option]')
const before = options()
check('layers are options named by layer name', before.length === 3 && before.every((x) => x.name.length > 0 && !glyph.test(x.name)), before.map((x) => `${x.name}${x.states.includes('selected') ? '*' : ''}`).join(','))
check('exactly the active layer is selected', before.filter((x) => x.states.includes('selected')).length === 1)

const ids = run(['eval', WEB, "JSON.stringify([...document.querySelectorAll('[data-layer-id]')].map(e=>[e.getAttribute('data-layer-id'),e.getAttribute('aria-label')]))"])
const pairs: Array<[string, string]> = JSON.parse(JSON.parse(ids.trim().split('\n').pop()!))
const [topId, topName] = pairs[0]!
const list = query('[role=listbox][aria-label=Layers]')[0]
if (list) run(['act', list.ref, 'focus'])
sleep(200)
keys('ArrowDown')
sleep(500)
const moved = options()
const selected = moved.find((x) => x.states.includes('selected'))
check('ArrowDown in the focused layer list selects the next layer', !!selected && selected.name === moved[1]?.name, selected?.name ?? 'none')

keys(']', 'Meta')
sleep(1200)
const after = options()
const byId = query(`[data-layer-id="${topId}"]`)
check('after reordering, the stable id still finds the same layer', byId.length === 1 && byId[0]!.name === topName, `${topId} → ${byId[0]?.name}`)
check('reordering changed the list order', after.map((x) => x.name).join(',') !== before.map((x) => x.name).join(','), after.map((x) => x.name).join(','))

const unnamed = query('input').filter((x) => x.name === '' && !x.states.includes('hidden'))
check('every visible text field has a name', unnamed.length === 0, `${unnamed.length} unnamed`)
const noisy = query('[role=region] *').filter((x) => x.role !== 'generic' && glyph.test(x.name))
check('no name carries an icon glyph or shortcut symbol', noisy.length === 0, noisy.slice(0, 3).map((x) => `${x.role} "${x.name}"`).join('; '))

console.log(failures === 0 ? 'PASS' : `FAIL (${failures})`)
process.exit(failures === 0 ? 0 : 1)
