import { isGroup } from '../model/layerTree.ts'
import { store } from '../state/store.ts'
import { op, type EditOp } from '../model/ops.ts'
import { releaseAsset } from '../session/assets.ts'
import { call, newId } from '../platform/rpc.ts'
import type { ExportFormat, LayerComp, LayerCompState, LayerNode, Snapshot } from '../model/types.ts'
import { guarded } from './internal.ts'
import { pickFolder, TempDoc, writeAsset } from './tempDoc.ts'

function capture(nodes: readonly LayerNode[]): Record<string, LayerCompState> {
  const out: Record<string, LayerCompState> = {}
  for (const n of nodes) {
    out[n.id] = { visible: n.visible, opacity: n.opacity, blend: n.blend_mode, x: n.bounds.x, y: n.bounds.y, style: n.style ?? null }
  }
  return out
}

function save(label: string, comps: readonly LayerComp[]): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit(label, [op('document.comps.set', '', { comps })]))
}

export function newLayerComp(): void {
  const doc = store.doc
  if (!doc) return
  const comps = doc.snapshot.comps ?? []
  const comp: LayerComp = { name: `Layer Comp ${comps.length + 1}`, visibility: true, position: true, appearance: true, layers: capture(doc.layers) }
  save('New Layer Comp', [...comps, comp])
}

export function updateLayerComp(index: number): void {
  const doc = store.doc
  const comps = doc?.snapshot.comps ?? []
  const comp = comps[index]
  if (!doc || !comp) return
  save('Update Layer Comp', comps.map((c, i) => (i === index ? { ...c, layers: capture(doc.layers) } : c)))
}

export function deleteLayerComp(index: number): void {
  const comps = store.doc?.snapshot.comps ?? []
  if (!comps[index]) return
  save('Delete Layer Comp', comps.filter((_, i) => i !== index))
}

export function compOps(nodes: readonly LayerNode[], comp: LayerComp): EditOp[] {
  const ops: EditOp[] = []
  for (const n of nodes) {
    const s = comp.layers[n.id]
    if (!s) continue
    if (comp.visibility && s.visible !== n.visible) ops.push(op('layer.visibility.set', n.id, { visible: s.visible }))
    if (comp.appearance) {
      if (s.opacity !== n.opacity) ops.push(op('layer.opacity.set', n.id, { opacity: s.opacity }))
      if (s.blend !== n.blend_mode) ops.push(op('layer.blend.set', n.id, { mode: s.blend }))
      if (JSON.stringify(s.style) !== JSON.stringify(n.style ?? null)) ops.push(op('layer.style.set', n.id, { style: s.style }))
    }
    const dx = s.x - n.bounds.x
    const dy = s.y - n.bounds.y
    if (comp.position && !isGroup(n) && n.bounds.w > 0 && (dx !== 0 || dy !== 0)) ops.push(op('layer.translate', n.id, { dx, dy }))
  }
  return ops
}

export function applyLayerComp(index: number): void {
  const doc = store.doc
  const comp = doc?.snapshot.comps?.[index]
  if (!doc || !comp) return
  const ops = compOps(doc.layers, comp)
  store.set({ activeComp: index })
  if (ops.length > 0) void guarded(() => doc.commit('Apply Layer Comp', ops))
}

export interface CompsToFilesOptions {
  readonly prefix: string
  readonly format: ExportFormat
  readonly quality: number
  readonly embedProfile: boolean
}

const COMP_EXTENSIONS: Record<ExportFormat, string> = { png: 'png', jpeg: 'jpg', gif: 'gif', tiff: 'tif', bmp: 'bmp', psd: 'psd' }

function fileSafe(name: string): string {
  return name.replace(/[\\/:*?"<>|\u0000-\u001f]+/g, '_').trim() || 'Layer Comp'
}

export function layerCompsToFiles(o: CompsToFilesOptions): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    const comps = doc?.snapshot.comps ?? []
    if (!doc || comps.length === 0) return
    const dir = await pickFolder()
    if (!dir) return
    const t0 = performance.now()
    for (const [i, comp] of comps.entries()) {
      store.set({ status: `Layer Comps to Files: ${i + 1} of ${comps.length} — ${comp.name}` })
      const snap = (await call<Snapshot>('document.duplicate', { document_id: doc.id, name: comp.name }, { idempotencyKey: newId('duplicate') })).result
      const temp = new TempDoc(snap.document_id, snap.revision)
      try {
        const ops = compOps(snap.nodes, comp)
        if (ops.length > 0) await temp.commit('Apply Layer Comp', ops)
        const asset = await temp.export(o.format, o.format === 'psd' ? {} : { quality: o.quality, convert_srgb: false, embed_profile: o.embedProfile })
        try {
          await writeAsset(dir, `${fileSafe(o.prefix)}_${String(i).padStart(4, '0')}_${fileSafe(comp.name)}.${COMP_EXTENSIONS[o.format]}`, asset)
        } finally {
          releaseAsset(asset)
        }
      } finally {
        await temp.close()
      }
    }
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    store.set({ status: `Exported ${comps.length} layer comp${comps.length === 1 ? '' : 's'} to ${dir.name} in ${seconds} s` })
  }) as Promise<void>
}
