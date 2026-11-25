import { render } from '../paint/text.ts'
import { releaseAsset } from '../session/assets.ts'
import { op, type EditOp } from '../model/ops.ts'
import { call, newId } from '../platform/rpc.ts'
import type { DocumentSession } from '../session/session.ts'
import { store } from '../state/store.ts'
import type { ExportFormat, LayerNode, Snapshot } from '../model/types.ts'
import { guarded } from './internal.ts'
import { pickFolder, TempDoc, writeAsset } from './tempDoc.ts'

export interface Variables {
  readonly text: readonly string[]
  readonly visibility: readonly string[]
}

export interface DataSets {
  readonly headers: readonly string[]
  readonly rows: readonly (readonly string[])[]
}

const defined = new Map<string, { vars: Variables; csv: string }>()

export function savedVariables(doc: DocumentSession): { vars: Variables; csv: string } | null {
  return defined.get(doc.id) ?? null
}

export function saveVariables(doc: DocumentSession, vars: Variables, csv: string): void {
  defined.set(doc.id, { vars, csv })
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

export function planDataSet(nodes: readonly LayerNode[], vars: Variables, sets: DataSets, index: number): PlannedEdit[] {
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
    const spec = { ...node.text, content: v }
    const { rect, rgba } = render(spec)
    out.push({ ops: [op('text.update', node.id, { text: spec, rect, binary_index: 0 })], bin: rgba })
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
    const plan = planDataSet(doc.layers, vars, sets, index)
    for (const [i, step] of plan.entries()) {
      await doc.commit('Apply Data Set', step.ops, { ...(step.bin ? { bin: step.bin } : {}), ...(i > 0 ? { amend: true } : {}) })
    }
    store.set({ status: `Data set ${index + 1} of ${sets.rows.length} applied` })
  }) as Promise<void>
}

const EXT: Record<ExportFormat, string> = { png: 'png', jpeg: 'jpg', gif: 'gif', tiff: 'tif', bmp: 'bmp', psd: 'psd' }

export function exportDataSets(doc: DocumentSession, vars: Variables, sets: DataSets, format: ExportFormat, nameColumn: string | null): Promise<void> {
  return guarded(async () => {
    if (sets.rows.length === 0) return
    const dir = await pickFolder()
    if (!dir) return
    const t0 = performance.now()
    const col = nameColumn ? sets.headers.indexOf(nameColumn) : -1
    for (const [i, row] of sets.rows.entries()) {
      store.set({ status: `Data Sets as Files: ${i + 1} of ${sets.rows.length}` })
      const snap = (await call<Snapshot>('document.duplicate', { document_id: doc.id, name: doc.snapshot.name }, { idempotencyKey: newId('duplicate') })).result
      const temp = new TempDoc(snap.document_id, snap.revision)
      try {
        for (const step of planDataSet(snap.nodes, vars, sets, i)) await temp.commit('Apply Data Set', step.ops, step.bin)
        const asset = await temp.export(format, format === 'psd' ? {} : { quality: 90, convert_srgb: true, embed_profile: false })
        try {
          const label = col >= 0 && row[col]?.trim() ? row[col]!.trim() : `${doc.snapshot.name}_${String(i + 1).padStart(2, '0')}`
          await writeAsset(dir, `${label.replace(/[\\/:*?"<>|\u0000-\u001f]+/g, '_')}.${EXT[format]}`, asset)
        } finally {
          releaseAsset(asset)
        }
      } finally {
        await temp.close()
      }
    }
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    store.set({ status: `Exported ${sets.rows.length} data set${sets.rows.length === 1 ? '' : 's'} to ${dir.name} in ${seconds} s` })
  }) as Promise<void>
}
