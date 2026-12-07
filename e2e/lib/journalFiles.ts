import { readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'

/** Offline edits of an editor journal folder for e2e/journal-recovery.ts (the session is stopped). */

export interface Layout {
  readonly file: string
  readonly generation: number
  readonly json: { readonly journal: string; readonly document?: string; readonly logs: readonly { readonly name: string; readonly pack: string }[]; readonly packs: readonly string[] }
}

export function frames(bytes: Buffer): { start: number; json: string }[] {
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

export function layoutOf(journal: string, id: string): Layout {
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

/** Flips one byte in the third record of the document's last log and leaves a stray temp file and a `.cut` copy beside it. */
export function corruptJournal(journal: string, id: string): void {
  const layout = layoutOf(journal, id)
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

/** Rewrites the document's format-2 files as one format-1 `<id>.wal` and `<id>.pack`. */
export function legacyJournal(journal: string, id: string): void {
  const layout = layoutOf(journal, id)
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
