import { parseCube, type CubeLut } from '../../model/cube.ts'
import { useSticky } from '../hooks/sticky.ts'
import { store } from '../../state/store.ts'
import type { FilterPreview } from '../../model/types.ts'
import { Field } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'
import { FilterDialog, useWorkerPreview } from './filters/shared.tsx'

type Picker = (o: unknown) => Promise<FileSystemFileHandle[]>

async function pickCube(): Promise<File | null> {
  const picker = (window as unknown as { showOpenFilePicker?: Picker }).showOpenFilePicker
  if (!picker) throw new Error('showOpenFilePicker is not available')
  try {
    const [handle] = await picker({ types: [{ description: '3D LUT', accept: { 'application/octet-stream': ['.cube'] } }], multiple: false })
    return handle ? await handle.getFile() : null
  } catch (error) {
    if ((error as DOMException).name === 'AbortError') return null
    throw error
  }
}

export function ColorLookupDialog() {
  const s = useSticky()
  const [lut, setLut] = s<CubeLut | null>(null)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'color_lookup', radius: 1, ...(lut ? { lut } : {}) }
  const ok = useWorkerPreview(filter, preview, !!lut, 150)
  useEnter(() => (lut ? ok() : close()))
  useCancel(close)
  const load = async () => {
    try {
      const file = await pickCube()
      if (file) setLut(parseCube(await file.text(), file.name))
    } catch (error) {
      store.set({ status: `Color Lookup: ${error instanceof Error ? error.message : String(error)}` })
    }
  }
  return (
    <FilterDialog title="Color Lookup" preview={preview} setPreview={setPreview} ok={lut ? ok : close}>
      <Field label="3DLUT File:">
        <button onPointerUp={() => void load()}>Load 3D LUT…</button>
      </Field>
      <span className="muted">{lut ? `${lut.name} · ${lut.size}×${lut.size}×${lut.size}` : 'No LUT loaded'}</span>
    </FilterDialog>
  )
}
