import { textOp } from '../paint/text.ts'
import { editContent } from '../../model/textRuns.ts'
import { op, type EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import type { ExportFormat, LayerNode } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'
import { TempDoc } from '../../session/tempDoc.ts'
import { pickFolder } from '../../platform/fileAccess.ts'
import { EXTENSION, fileSafe } from '../../formats/fileNames.ts'
import { notify } from '../../state/notify.ts'
import { ExportLog, FolderWrites } from '../document/fileWrites.ts'

export interface Variables {
  readonly text: readonly string[]
  readonly visibility: readonly string[]
}

export interface DataSets {
  readonly headers: readonly string[]
  readonly rows: readonly (readonly string[])[]
}

const defined = new WeakMap<DocumentSession, { vars: Variables; csv: string }>()

export function savedVariables(doc: DocumentSession): { vars: Variables; csv: string } | null {
  return defined.get(doc) ?? null
}

export function saveVariables(doc: DocumentSession, vars: Variables, csv: string): void {
  defined.set(doc, { vars, csv })
}

export function parseCsv(text: string): DataSets {
  const rows: string[][] = []
  let row: string[] = []
  let cell = ''
  let quoted = false
  for (let i = 0; i < text.length; i++) {
    const ch = text[i]!
    if (quoted) {
      if (ch === '"' && text[i + 1] === '"') {
        cell += '"'
        i++
      } else if (ch === '"') quoted = false
      else cell += ch
    } else if (ch === '"') quoted = true
    else if (ch === ',' || ch === '\t') {
      row.push(cell)
      cell = ''
    } else if (ch === '\n' || ch === '\r') {
      if (ch === '\r' && text[i + 1] === '\n') i++
      row.push(cell)
      cell = ''
      if (row.some((c) => c.trim() !== '')) rows.push(row)
      row = []
    } else cell += ch
  }
  row.push(cell)
  if (row.some((c) => c.trim() !== '')) rows.push(row)
  const [headers = [], ...body] = rows
  return { headers: headers.map((h) => h.trim()), rows: body }
}

function shown(value: string): boolean {
  return !/^(false|0|no|hidden|invisible|off)$/i.test(value.trim())
}

export interface PlannedEdit {
  readonly ops: EditOp[]
  readonly bin?: Uint8Array
}

export async function planDataSet(nodes: readonly LayerNode[], vars: Variables, sets: DataSets, index: number): Promise<PlannedEdit[]> {
  const row = sets.rows[index]
  if (!row) return []
  const out: PlannedEdit[] = []
  const value = (name: string) => {
    const col = sets.headers.indexOf(name)
    return col >= 0 ? (row[col] ?? '') : null
  }
  for (const name of vars.text) {
    const node = nodes.find((n) => n.name === name && n.text)
    const v = value(name)
    if (!node?.text || v === null || v === node.text.content) continue
    const made = await textOp('text.update', node.id, editContent(node.text, v))
    out.push({ ops: [made.edit], ...(made.bin ? { bin: made.bin } : {}) })
  }
  const vis: EditOp[] = []
  for (const name of vars.visibility) {
    const node = nodes.find((n) => n.name === name)
    const v = value(name)
    if (!node || v === null || shown(v) === node.visible) continue
    vis.push(op('layer.visibility.set', node.id, { visible: shown(v) }))
  }
  if (vis.length > 0) out.push({ ops: vis })
  return out
}

export function applyDataSet(doc: DocumentSession, vars: Variables, sets: DataSets, index: number): Promise<void> {
  return guarded(async () => {
    const plan = await planDataSet(doc.layers, vars, sets, index)
    for (const [i, step] of plan.entries()) {
      await doc.commit('Apply Data Set', step.ops, { ...(step.bin ? { bin: step.bin } : {}), ...(i > 0 ? { amend: true } : {}) })
    }
    store.set({ status: `Data set ${index + 1} of ${sets.rows.length} applied` })
  }) as Promise<void>
}

export function exportDataSets(doc: DocumentSession, vars: Variables, sets: DataSets, format: ExportFormat, nameColumn: string | null): Promise<void> {
  return guarded(async () => {
    if (sets.rows.length === 0) return
    const dir = await pickFolder()
    if (!dir) return
    const t0 = performance.now()
    const col = nameColumn ? sets.headers.indexOf(nameColumn) : -1
    const out = new FolderWrites()
    const log = new ExportLog()
    let written = 0
    for (const [i, row] of sets.rows.entries()) {
      store.set({ status: `Data Sets as Files: ${i + 1} of ${sets.rows.length}` })
      await TempDoc.use(TempDoc.duplicate(doc), async (temp) => {
        for (const step of await planDataSet(temp.snapshot.nodes, vars, sets, i)) await temp.commit('Apply Data Set', step.ops, step.bin)
        const label = col >= 0 && row[col]?.trim() ? row[col]!.trim() : `${doc.snapshot.name}_${String(i + 1).padStart(2, '0')}`
        const file = await out.file(dir, `${fileSafe(label, '_')}.${EXTENSION[format]}`)
        if (!file) return
        log.record(file.name, await temp.exportTo(file, format, format === 'psd' ? {} : { quality: 90, convert_srgb: true, embed_profile: false }))
        written += 1
      })
    }
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    notify('info', `Exported ${written} data set${written === 1 ? '' : 's'} to ${dir.name} in ${seconds} s${log.note()}${out.note()}`)
  }) as Promise<void>
}
