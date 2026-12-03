import { spawnSync, type SpawnSyncReturns } from 'node:child_process'
import { readFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

export const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..', '..')
export const CLI = process.env.ACDEV_CLI ?? join(ROOT, '..', 'build', 'acdev-o36')
export const WEB = process.env.ACDEV_WEB ?? appId()
export const RECOVER = 'Recover Documents'

export const E2E_SCREEN = { width: 1280, height: 800 } as const

export type InputEvent = Record<string, unknown>
export type Point = readonly [number, number]

export interface Screen {
  readonly width: number
  readonly height: number
  readonly dpr: number
}

export interface ConsoleLine {
  readonly seq: number
  readonly level: string
  readonly text: string
}

export function appId(root = ROOT): string {
  return /"id"\s*:\s*"([^"]+)"/.exec(readFileSync(join(root, 'acde.config.jsonc'), 'utf8'))?.[1] ?? 'dopame-prism'
}

export const sleep = (ms: number): Promise<void> => new Promise((resolve) => setTimeout(resolve, ms))

export async function until<T>(what: string, timeoutMs: number, probe: () => T | null | undefined | false, everyMs = 250): Promise<T> {
  const t0 = Date.now()
  for (;;) {
    let got: T | null | undefined | false = null
    try {
      got = probe()
    } catch {
      got = null
    }
    if (got !== null && got !== undefined && got !== false) return got
    if (Date.now() - t0 > timeoutMs) throw new Error(`timed out after ${timeoutMs} ms waiting for ${what}`)
    await sleep(everyMs)
  }
}

export function chord(key: string, mods: readonly string[] = []): InputEvent[] {
  return [
    ...mods.map((m) => ({ type: 'keydown', key: m })),
    { type: 'keydown', key },
    { type: 'keyup', key },
    ...[...mods].reverse().map((m) => ({ type: 'keyup', key: m })),
  ]
}

export function clickEvents(x: number, y: number): InputEvent[] {
  return [{ type: 'move', x, y }, { type: 'down', x, y, button: 'left' }, { type: 'up', x, y, button: 'left' }]
}

export function dragEvents(points: readonly Point[]): InputEvent[] {
  const [x0, y0] = points[0]!
  const events: InputEvent[] = [{ type: 'move', x: x0, y: y0 }, { type: 'down', x: x0, y: y0, button: 'left' }]
  for (const [x, y] of points.slice(1)) events.push({ type: 'move', x, y })
  const [x1, y1] = points[points.length - 1]!
  events.push({ type: 'up', x: x1, y: y1, button: 'left' })
  return events
}

export const MODAL = `document.querySelector('[aria-modal="true"]')?.getAttribute('aria-label') ?? null`

export class Acdev {
  constructor(
    readonly session: string | null,
    readonly web = WEB,
    readonly cliPath = CLI,
  ) {}

  run(cmd: string, ...args: string[]): SpawnSyncReturns<string> {
    return spawnSync(this.cliPath, [cmd, ...(this.session ? ['--session', this.session] : []), ...args], { encoding: 'utf8', maxBuffer: 256 << 20 })
  }

  cli(cmd: string, ...args: string[]): string {
    const r = this.run(cmd, ...args)
    if (r.status !== 0) throw new Error(`acdev ${cmd} ${args.join(' ').slice(0, 80)} failed: ${r.error?.message ?? r.stderr.trim()}`)
    return r.stdout
  }

  page<T>(expr: string): T {
    return JSON.parse(this.cli('eval', this.web, expr)) as T
  }

  input(events: readonly InputEvent[]): void {
    this.cli('input', this.web, JSON.stringify(events))
  }

  press(key: string, ...mods: string[]): void {
    this.input(chord(key, mods))
  }

  click(x: number, y: number): void {
    this.input(clickEvents(x, y))
  }

  drag(points: readonly Point[]): void {
    this.input(dragEvents(points))
  }

  shot(file: string): void {
    this.cli('shot', this.web, '-o', file)
  }

  choose(...args: string[]): void {
    this.cli('choose', ...args)
  }

  console(...args: string[]): string {
    return this.cli('console', '--web', this.web, ...args)
  }

  consoleLines(since: number | null): ConsoleLine[] {
    const out: ConsoleLine[] = []
    for (const line of this.console(...(since === null ? [] : ['--since', String(since)])).split('\n')) {
      const m = /^\s*(\d+)\s+(\w+)\s+\S+\s+(.*)$/.exec(line)
      if (m) out.push({ seq: Number(m[1]), level: m[2]!, text: m[3]! })
    }
    return out
  }

  lastSeq(): number {
    const lines = this.consoleLines(null)
    return lines.length > 0 ? lines[lines.length - 1]!.seq : 0
  }

  modal(): string | null {
    return this.page<string | null>(MODAL)
  }

  screen(): Screen {
    return this.page<Screen>('({ width: innerWidth, height: innerHeight, dpr: devicePixelRatio })')
  }

  requireScreen(): Screen {
    const s = this.screen()
    if (s.width === E2E_SCREEN.width && s.height === E2E_SCREEN.height) return s
    throw new Error(
      `the page is ${s.width} x ${s.height}, not ${E2E_SCREEN.width} x ${E2E_SCREEN.height}: start the session with bun run dev:e2e, ` +
        'which pins the screen with ACDE_SIZE; on a screen the OS sizes, canvas-relative input lands on other document pixels',
    )
  }
}
