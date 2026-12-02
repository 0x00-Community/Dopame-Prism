import { writeFileSync } from 'node:fs'
import { Acdev, sleep, type InputEvent, type Point } from './lib/acdev.ts'
import { TAB_COUNT } from './lib/dom.ts'

type Sample = readonly [number, number, number, number]
type Entry = readonly [string, number, number, number, number, number, number, readonly Sample[]]

interface Args {
  readonly cmd: string
  readonly session: string
  readonly flags: ReadonlyMap<string, string>
}

function parseArgs(argv: readonly string[]): Args {
  const flags = new Map<string, string>()
  let cmd = ''
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i]!
    if (a.startsWith('--')) {
      const next = argv[i + 1]
      if (next === undefined || next.startsWith('--')) flags.set(a.slice(2), 'true')
      else {
        flags.set(a.slice(2), next)
        i++
      }
    } else if (!cmd) cmd = a
  }
  const session = flags.get('session') ?? process.env.ACDEV_SESSION ?? ''
  if (!cmd || !session) {
    console.error(
      'usage: bun e2e/os-workloads.ts <probe|pointer|hover|remove|quick|draw|selmask|lasso|tabs|pan|frames|open> --session <pid> [--runs n] [--out file] [--file path] [--tool key] [--marker text] [--radius r] [--max-p99 ms]',
    )
    process.exit(2)
  }
  return { cmd, session, flags }
}

const args = parseArgs(process.argv.slice(2))
const flag = (name: string, fallback: string): string => args.flags.get(name) ?? fallback
const num = (name: string, fallback: number): number => Number(flag(name, String(fallback)))

const acdev = new Acdev(args.session)

const PROBE = `(() => {
  const w = window
  if (w.__o21) { w.__o21.log.length = 0; w.__o21.frames.length = 0; w.__o21.g = 0; return 'reset' }
  const state = { log: [], frames: [], g: 0 }
  const rec = (e) => {
    if (e.type === 'pointerdown') state.g++
    const co = e.type === 'pointermove' && e.getCoalescedEvents ? e.getCoalescedEvents() : []
    state.log.push([e.type, state.g, e.clientX, e.clientY, e.buttons, +e.timeStamp.toFixed(2), +performance.now().toFixed(2),
      co.map((c) => [c.clientX, c.clientY, +c.timeStamp.toFixed(2), c.buttons])])
  }
  for (const t of ['pointerdown', 'pointermove', 'pointerup', 'pointercancel']) w.addEventListener(t, rec, { capture: true })
  const tick = (t) => { state.frames.push(+t.toFixed(2)); if (state.frames.length > 200000) state.frames.splice(0, 100000); requestAnimationFrame(tick) }
  requestAnimationFrame(tick)
  w.__o21 = state
  return 'installed'
})()`

function viewport(): [number, number, number, number] {
  return acdev.page<[number, number, number, number]>(
    `(() => { const c = [...document.querySelectorAll('canvas')].sort((a, b) => b.clientWidth * b.clientHeight - a.clientWidth * a.clientHeight)[0]; const r = c.getBoundingClientRect(); return [r.x, r.y, r.width, r.height] })()`,
  )
}

function path(kind: string, box: readonly [number, number, number, number], n: number, phase: number, radius = 0.3): Point[] {
  const [x, y, w, h] = box
  const pts: Point[] = []
  for (let i = 0; i <= n; i++) {
    const t = i / n
    if (kind === 'wave') pts.push([x + w * (0.2 + 0.6 * t), y + h * (0.5 + 0.25 * Math.sin(t * Math.PI * 4 + phase))])
    else if (kind === 'loop') pts.push([x + w * (0.5 + radius * Math.cos(t * Math.PI * 2 + phase)), y + h * (0.5 + radius * Math.sin(t * Math.PI * 2 + phase))])
    else pts.push([x + w * (0.25 + 0.5 * t), y + h * (0.45 + 0.1 * t)])
  }
  return pts.map(([a, b]) => [Math.round(a * 4) / 4, Math.round(b * 4) / 4] as Point)
}

function gesture(pts: readonly Point[], waitMs: number, mods: readonly string[] = []): InputEvent[] {
  const first = pts[0]!
  const last = pts[pts.length - 1]!
  const ev: InputEvent[] = mods.map((m) => ({ type: 'keydown', key: m }))
  ev.push({ type: 'move', x: first[0], y: first[1] }, { type: 'down', x: first[0], y: first[1], button: 'left' })
  for (const p of pts.slice(1)) {
    ev.push({ type: 'move', x: p[0], y: p[1] })
    if (waitMs > 0) ev.push({ type: 'wait', ms: waitMs })
  }
  ev.push({ type: 'up', x: last[0], y: last[1], button: 'left' })
  for (const m of [...mods].reverse()) ev.push({ type: 'keyup', key: m })
  return ev
}

function distToPath(p: Point, pts: readonly Point[]): number {
  let best = Infinity
  for (let i = 0; i + 1 < pts.length; i++) {
    const [ax, ay] = pts[i]!
    const [bx, by] = pts[i + 1]!
    const dx = bx - ax
    const dy = by - ay
    const len = dx * dx + dy * dy
    const t = len === 0 ? 0 : Math.max(0, Math.min(1, ((p[0] - ax) * dx + (p[1] - ay) * dy) / len))
    best = Math.min(best, Math.hypot(p[0] - (ax + t * dx), p[1] - (ay + t * dy)))
  }
  if (pts.length === 1) best = Math.hypot(p[0] - pts[0]![0], p[1] - pts[0]![1])
  return best
}

interface GestureReport {
  readonly gesture: number
  readonly injected: number
  readonly events: number
  readonly samples: number
  readonly foreign: readonly (readonly [number, number, number, number])[]
  readonly backwards: number
  readonly afterUp: number
  readonly maxGap: number
}

function analyse(log: readonly Entry[], paths: ReadonlyMap<number, readonly Point[]>): GestureReport[] {
  const out: GestureReport[] = []
  for (const [g, pts] of paths) {
    const entries = log.filter((e) => e[1] === g)
    let samples = 0
    let backwards = 0
    let afterUp = 0
    let maxGap = 0
    let lastT = -Infinity
    let up = false
    const foreign: [number, number, number, number][] = []
    for (const e of entries) {
      if (e[0] === 'pointerup') up = true
      if (e[0] !== 'pointermove') continue
      const list: readonly Sample[] = e[7].length ? e[7] : [[e[2], e[3], e[5], e[4]]]
      for (const s of list) {
        samples++
        if (s[2] < lastT) backwards++
        if (lastT > -Infinity) maxGap = Math.max(maxGap, s[2] - lastT)
        lastT = s[2]
        if (up && s[3] !== 0) afterUp++
        const d = distToPath([s[0], s[1]], pts)
        if (s[3] !== 0 && d > 1.5) foreign.push([s[0], s[1], s[2], +d.toFixed(1)])
      }
    }
    out.push({ gesture: g, injected: pts.length, events: entries.length, samples, foreign, backwards, afterUp, maxGap: +maxGap.toFixed(1) })
  }
  return out
}

function frameStats(frames: readonly number[]): Record<string, number> {
  const d: number[] = []
  for (let i = 1; i < frames.length; i++) d.push(frames[i]! - frames[i - 1]!)
  if (!d.length) return { frames: 0 }
  const s = [...d].sort((a, b) => a - b)
  const q = (p: number): number => +s[Math.min(s.length - 1, Math.floor(p * s.length))]!.toFixed(2)
  return { frames: d.length, p50: q(0.5), p95: q(0.95), p99: q(0.99), max: q(1), over33: d.filter((x) => x > 33.4).length, over50: d.filter((x) => x > 50).length }
}

async function selectTool(key: string, marker: string | null): Promise<void> {
  acdev.press(key)
  await sleep(300)
  if (!marker) return
  for (let i = 0; i < 6; i++) {
    if (acdev.page<boolean>(`document.body.textContent.includes(${JSON.stringify(marker)})`)) return
    acdev.press(key.toUpperCase(), 'Shift')
    await sleep(300)
  }
  throw new Error(`tool with ${marker} not found under ${key}`)
}

function stamp(label: string): void {
  console.log(`[o21] ${new Date().toISOString()} ${label}`)
}

async function pointerRuns(): Promise<void> {
  const runs = num('runs', 10)
  const kind = flag('path', 'wave')
  const n = num('points', 60)
  const waitMs = num('wait', 0)
  acdev.page<string>(PROBE)
  acdev.page<string>(PROBE)
  const box = viewport()
  const paths = new Map<number, readonly Point[]>()
  stamp(`pointer start runs=${runs} path=${kind} points=${n} wait=${waitMs} box=${box.join(',')}`)
  for (let r = 1; r <= runs; r++) {
    const pts = path(kind, box, n, r * 0.7)
    paths.set(r, pts)
    acdev.input(gesture(pts, waitMs))
    await sleep(num('gap', 600))
    if (flag('escape', 'false') === 'true') acdev.press('Escape')
  }
  stamp('pointer end')
  await sleep(500)
  const log = acdev.page<Entry[]>('window.__o21.log')
  const frames = acdev.page<number[]>('window.__o21.frames')
  const report = analyse(log, paths)
  const out = flag('out', '')
  if (out) writeFileSync(out, JSON.stringify({ box, paths: [...paths], log, report }, null, 0))
  let foreign = 0
  for (const r of report) {
    foreign += r.foreign.length
    console.log(
      `gesture ${r.gesture}: injected ${r.injected}, events ${r.events}, samples ${r.samples}, foreign ${r.foreign.length}, backwards ${r.backwards}, afterUp ${r.afterUp}, maxGap ${r.maxGap} ms` +
        (r.foreign.length ? ` first foreign ${JSON.stringify(r.foreign.slice(0, 3))}` : ''),
    )
  }
  console.log(`total foreign samples ${foreign} in ${report.length} gestures; frames ${JSON.stringify(frameStats(frames))}`)
}

const BUSY = `(() => {
  const w = window
  if (w.__busy) { w.__busy.on = false }
  const s = { on: true, busy: 0, gaps: [], since: performance.now() }
  const ch = new MessageChannel()
  let last = performance.now()
  ch.port1.onmessage = () => {
    const t = performance.now()
    const gap = t - last
    if (gap > 1) { s.busy += gap; s.gaps.push(+gap.toFixed(2)) }
    last = performance.now()
    if (s.on) ch.port2.postMessage(0)
  }
  ch.port2.postMessage(0)
  w.__busy = s
  return 'busy probe'
})()`

const CANVAS2D = `(() => {
  const w = window
  const P = CanvasRenderingContext2D.prototype
  if (!w.__c2d) {
    const s = { calls: 0, ms: 0 }
    for (const name of ['fillText', 'measureText', 'stroke', 'fillRect', 'clearRect', 'beginPath', 'moveTo', 'lineTo']) {
      const f = P[name]
      P[name] = function (...a) { const t = performance.now(); try { return f.apply(this, a) } finally { s.calls++; s.ms += performance.now() - t } }
    }
    w.__c2d = s
  }
  w.__c2d.calls = 0
  w.__c2d.ms = 0
  return 'canvas2d probe'
})()`

async function hover(): Promise<void> {
  const runs = num('runs', 3)
  const n = num('points', 300)
  const wait = num('wait', 8)
  if (!acdev.page<boolean>("!!document.querySelector('.ruler.top')")) {
    acdev.press('r', 'Meta')
    await sleep(500)
  }
  const box = viewport()
  const rows: string[] = []
  for (let r = 1; r <= runs; r++) {
    const pts = path(flag('path', 'wave'), box, n, r * 0.7)
    const ev: InputEvent[] = []
    for (const p of pts) ev.push({ type: 'move', x: p[0], y: p[1] }, { type: 'wait', ms: wait })
    acdev.page<string>(CANVAS2D)
    acdev.page<string>(BUSY)
    const t0 = Date.now()
    acdev.input(ev)
    await sleep(300)
    const c2d = acdev.page<{ calls: number; ms: number }>('window.__c2d')
    const res = acdev.page<{ busy: number; gaps: number[]; since: number; now: number }>('(() => { const s = window.__busy; s.on = false; return { busy: s.busy, gaps: s.gaps, since: s.since, now: performance.now() } })()')
    const span = res.now - res.since
    const gaps = [...res.gaps].sort((a, b) => a - b)
    const pct = (q: number) => gaps[Math.min(gaps.length - 1, Math.floor(q * gaps.length))] ?? 0
    const row = `hover ${r}: ${n} moves in ${Date.now() - t0} ms wall, page busy ${res.busy.toFixed(0)} ms of ${span.toFixed(0)} ms (${((100 * res.busy) / span).toFixed(1)} %), gaps>1ms ${gaps.length}, p50 ${pct(0.5)} p95 ${pct(0.95)} max ${gaps[gaps.length - 1] ?? 0} ms; canvas 2D calls ${c2d.calls} taking ${c2d.ms.toFixed(1)} ms`
    rows.push(row)
    console.log(row)
    await sleep(num('gap', 500))
  }
  const out = flag('out', '')
  if (out) writeFileSync(out, `${rows.join('\n')}\n`)
}

async function drawLoad(tool: string, marker: string | null, kind: string, n: number, runs: number, gap: number, after: (() => void) | null): Promise<void> {
  if (tool) await selectTool(tool, marker)
  acdev.page<string>(PROBE)
  acdev.page<string>(PROBE)
  const box = viewport()
  for (let r = 1; r <= runs; r++) {
    const pts = path(kind, box, n, r * 0.9)
    const t0 = Date.now()
    stamp(`gesture ${r} start`)
    acdev.input(gesture(pts, num('wait', 0)))
    stamp(`gesture ${r} injected in ${Date.now() - t0} ms`)
    if (after) after()
    await sleep(gap)
  }
  const frames = acdev.page<number[]>('window.__o21.frames')
  const stats = frameStats(frames)
  console.log(`frames ${JSON.stringify(stats)}`)
  const limit = num('max-p99', 0)
  if (limit > 0 && (stats.p99 ?? 0) > limit) {
    console.error(`frame p99 ${stats.p99} ms is above --max-p99 ${limit} ms`)
    process.exitCode = 1
  }
}

async function lasso(): Promise<void> {
  await selectTool('l', 'Frequency:')
  acdev.page<string>(PROBE)
  acdev.page<string>(PROBE)
  const box = viewport()
  for (let r = 1; r <= num('runs', 2); r++) {
    const pts = path('loop', box, num('points', 400), r * 0.9, num('radius', 0.3))
    const [x, y] = pts[0]!
    const ev: InputEvent[] = [
      { type: 'move', x, y },
      { type: 'down', x, y, button: 'left' },
      { type: 'up', x, y, button: 'left' },
    ]
    for (const p of pts.slice(1, -2)) {
      ev.push({ type: 'move', x: p[0], y: p[1] })
      ev.push({ type: 'wait', ms: num('wait', 8) })
    }
    stamp(`lasso ${r} start`)
    acdev.input(ev)
    stamp(`lasso ${r} end`)
    acdev.press('Escape')
    await sleep(num('gap', 1500))
  }
  const frames = acdev.page<number[]>('window.__o21.frames')
  console.log(`frames ${JSON.stringify(frameStats(frames))}`)
}

async function selectAndMask(): Promise<void> {
  await selectTool('m', null)
  const [x, y, w, h] = viewport()
  const corners: Point[] = []
  for (let i = 0; i <= 20; i++) corners.push([Math.round(x + w * (0.3 + 0.4 * (i / 20))), Math.round(y + h * (0.15 + 0.7 * (i / 20)))])
  acdev.input(gesture(corners, 0))
  await sleep(800)
  acdev.press('r', 'Alt', 'Meta')
  for (let i = 0; i < 20 && !acdev.page<boolean>("document.body.textContent.includes('View Mode')"); i++) await sleep(250)
  await sleep(1500)
  await drawLoad('', null, flag('path', 'line'), num('points', 200), num('runs', 3), num('gap', 3000), null)
  acdev.press('Escape')
}

async function open(file: string): Promise<void> {
  const n = acdev.page<number>(TAB_COUNT)
  acdev.choose('open', file)
  acdev.press('o', 'Meta')
  for (let i = 0; i < 240; i++) {
    await sleep(250)
    if (acdev.page<number>(TAB_COUNT) > n) return
  }
  throw new Error(`${file} did not open`)
}

async function tabs(): Promise<void> {
  const rounds = num('rounds', 3)
  const dwell = num('dwell', 400)
  acdev.page<string>(PROBE)
  acdev.page<string>(PROBE)
  const tabsXY = acdev.page<[number, number][]>(
    "[...document.querySelectorAll('.doc-tab')].map((t) => { const r = t.getBoundingClientRect(); return [Math.round(r.x + r.width / 3), Math.round(r.y + r.height / 2)] })",
  )
  stamp(`tabs start ${tabsXY.length} tabs rounds=${rounds} dwell=${dwell}`)
  for (let r = 0; r < rounds; r++) {
    for (const [x, y] of tabsXY) {
      acdev.input([
        { type: 'move', x, y },
        { type: 'down', x, y, button: 'left' },
        { type: 'up', x, y, button: 'left' },
      ])
      await sleep(dwell)
    }
  }
  stamp('tabs end')
  const frames = acdev.page<number[]>('window.__o21.frames')
  console.log(`frames ${JSON.stringify(frameStats(frames))}`)
}

async function pan(): Promise<void> {
  const rounds = num('rounds', 4)
  acdev.page<string>(PROBE)
  acdev.page<string>(PROBE)
  const [x, y, w, h] = viewport()
  const cx = Math.round(x + w / 2)
  const cy = Math.round(y + h / 2)
  stamp(`pan start rounds=${rounds}`)
  for (let r = 0; r < rounds; r++) {
    acdev.press('1', 'Meta')
    await sleep(400)
    const pts: Point[] = []
    for (let i = 0; i <= 80; i++) {
      const t = i / 80
      pts.push([Math.round(cx + w * 0.35 * Math.sin(t * Math.PI * 2)), Math.round(cy + h * 0.3 * Math.sin(t * Math.PI * 4))])
    }
    const ev = gesture(pts, 0, ['Space'])
    acdev.input(ev)
    await sleep(300)
    for (let z = 0; z < 6; z++) {
      acdev.press('-', 'Meta')
      await sleep(150)
    }
    for (let z = 0; z < 6; z++) {
      acdev.input([{ type: 'wheel', x: cx + (z - 3) * 40, y: cy, dx: 0, dy: -60 }])
      await sleep(80)
    }
    acdev.press('0', 'Meta')
    await sleep(400)
  }
  stamp('pan end')
  const frames = acdev.page<number[]>('window.__o21.frames')
  console.log(`frames ${JSON.stringify(frameStats(frames))}`)
}

async function main(): Promise<void> {
  for (let i = 0; i < 10 && acdev.page<boolean>("document.body.textContent.includes('Recover Documents')"); i++) {
    acdev.press('Escape')
    await sleep(400)
  }
  switch (args.cmd) {
    case 'probe':
      console.log(acdev.page<string>(PROBE))
      break
    case 'frames':
      console.log(JSON.stringify(frameStats(acdev.page<number[]>('window.__o21.frames'))))
      break
    case 'open':
      await open(flag('file', ''))
      break
    case 'pointer':
      if (args.flags.has('tool')) await selectTool(flag('tool', ''), args.flags.get('marker') ?? null)
      await pointerRuns()
      break
    case 'remove':
      await drawLoad('j', flag('marker', 'Remove after each stroke'), flag('path', 'wave'), num('points', 400), num('runs', 3), num('gap', 2500), null)
      break
    case 'quick':
      await drawLoad('w', flag('marker', 'Drag over the area'), flag('path', 'wave'), num('points', 300), num('runs', 3), num('gap', 2000), null)
      break
    case 'draw':
      await drawLoad(flag('tool', ''), args.flags.get('marker') ?? null, flag('path', 'wave'), num('points', 300), num('runs', 3), num('gap', 2500), null)
      break
    case 'selmask':
      await selectAndMask()
      break
    case 'lasso':
      await lasso()
      break
    case 'tabs':
      await tabs()
      break
    case 'pan':
      await pan()
      break
    case 'hover':
      if (args.flags.has('tool')) await selectTool(flag('tool', ''), args.flags.get('marker') ?? null)
      await hover()
      break
    default:
      throw new Error(`unknown command ${args.cmd}`)
  }
}

await main()
