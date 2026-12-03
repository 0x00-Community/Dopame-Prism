import { type Acdev, RECOVER, sleep, until as untilEvery } from './acdev.ts'
import { ACTIVE_TAB_TITLE, ACTIVE_TOOL, LAYER_NAMES, largestCanvas, TAB_COUNT } from './dom.ts'

export type Rect = readonly [number, number, number, number]

export class EditorUi {
  constructor(readonly acdev: Acdev) {}

  until<T>(what: string, ms: number, probe: () => T | null | undefined | false): Promise<T> {
    return untilEvery(what, ms, probe, 200)
  }

  recoverShown(): boolean {
    return this.acdev.page<boolean>(
      `[...document.querySelectorAll('[aria-modal="true"]')].some((e) => e.getAttribute('aria-label') === ${JSON.stringify(RECOVER)})`,
    )
  }

  async dismissRecover(): Promise<void> {
    for (let i = 0; i < 10 && this.recoverShown(); i++) {
      this.acdev.press('Escape')
      await sleep(500)
    }
    if (this.recoverShown()) throw new Error('the Recover Documents dialog stays up')
  }

  async settle(): Promise<void> {
    const line = await this.until('the page to report journal.list ([recovery] line)', 60_000, () => {
      const lines = this.acdev.console().split('\n')
      const start = lines.findLastIndex((l) => l.includes('[editor] webgpu ') || l.includes('[editor] cpu display'))
      return start < 0 ? null : lines.slice(start).find((l) => l.includes('[recovery] '))
    })
    const offered = /\[recovery\] (\d+) journals offered/.exec(line)
    if (offered && Number(offered[1]) > 0) await this.until('the Recover Documents dialog', 15_000, () => this.recoverShown()).catch(() => null)
    await this.dismissRecover()
    const open = this.acdev.modal()
    if (open !== null) throw new Error(`the "${open}" dialog is open; start from a page with no dialog`)
  }

  async enter(): Promise<void> {
    await this.dismissRecover()
    this.acdev.press('Enter')
  }

  centreOf(selector: string, text: string): [number, number] | null {
    return this.acdev.page<[number, number] | null>(`(() => {
    const want = ${JSON.stringify(text)}
    const all = [...document.querySelectorAll(${JSON.stringify(selector)})]
    const el = all.find((e) => (e.getAttribute('aria-label') ?? e.textContent ?? '').trim() === want)
      ?? all.find((e) => (e.textContent ?? '').trim().startsWith(want))
    if (!el) return null
    el.scrollIntoView({ block: 'nearest' })
    const r = el.getBoundingClientRect()
    if (r.width === 0) return null
    return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)]
  })()`)
  }

  async clickText(selector: string, text: string): Promise<void> {
    const xy = await this.until(`"${text}" (${selector})`, 10_000, () => this.centreOf(selector, text))
    this.acdev.click(xy[0], xy[1])
    await sleep(350)
  }

  async menu(...path: string[]): Promise<void> {
    await this.clickText('[role=menubar] [role=menuitem]', path[0]!)
    for (const item of path.slice(1, -1)) {
      const xy = await this.until(`submenu "${item}"`, 10_000, () => this.centreOf('[role=menu] [role=menuitem]', item))
      this.acdev.input([{ type: 'move', x: xy[0], y: xy[1] }])
      await sleep(400)
    }
    await this.clickText('[role=menu] [role^=menuitem]', path[path.length - 1]!)
  }

  activeTool(): string {
    return this.acdev.page<string>(ACTIVE_TOOL)
  }

  async tool(label: string, key: string): Promise<void> {
    this.acdev.press(key.toLowerCase())
    await sleep(250)
    for (let i = 0; i < 6 && this.activeTool() !== label; i++) {
      this.acdev.press(key.toLowerCase(), 'Shift')
      await sleep(250)
    }
    if (this.activeTool() !== label) throw new Error(`cannot pick ${label} with ${key}: ${this.activeTool()}`)
  }

  canvasRect(): Rect | null {
    return this.acdev.page<Rect | null>(`(() => {
    const c = ${largestCanvas()}
    return c ? [Math.round(c.x), Math.round(c.y), Math.round(c.width), Math.round(c.height)] : null
  })()`)
  }

  view(): Rect {
    const r = this.canvasRect()
    if (!r) throw new Error('no canvas')
    return r
  }

  title(): string {
    return this.acdev.page<string>(ACTIVE_TAB_TITLE)
  }

  tabs(): number {
    return this.acdev.page<number>(TAB_COUNT)
  }

  layers(): string[] {
    return this.acdev.page<string[]>(LAYER_NAMES)
  }

  status(): string {
    return this.acdev.page<string>(`([...document.querySelectorAll('[class*=status]')].pop()?.textContent ?? '').trim().slice(0, 160)`)
  }
}
