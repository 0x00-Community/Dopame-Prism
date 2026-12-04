import { useState } from 'react'
import { docSource, fileSource, photomerge, type StackSource } from '../../../actions/index.ts'
import type { PanoLayout } from '../../../model/ops.ts'
import { pickImages } from '../../../platform/fileAccess.ts'
import { store } from '../../../state/store.ts'
import { Check } from '../../widgets/widgets.tsx'
import { DialogFrame, close, Radios } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

const LAYOUTS: readonly { id: PanoLayout; label: string }[] = [
  { id: 'auto', label: 'Auto' },
  { id: 'perspective', label: 'Perspective' },
  { id: 'cylindrical', label: 'Cylindrical' },
  { id: 'spherical', label: 'Spherical' },
  { id: 'collage', label: 'Collage' },
  { id: 'reposition', label: 'Reposition' },
]

interface Entry {
  readonly key: string
  readonly source: StackSource
}

let entryCount = 0

const entry = (source: StackSource): Entry => ({ key: `s${++entryCount}`, source })

export function PhotomergeDialog() {
  const keep = useDialogValues()
  const [layout, setLayout] = keep<PanoLayout>('auto')
  const [blend, setBlend] = keep(true)
  const [vignette, setVignette] = keep(false)
  const [distortion, setDistortion] = keep(false)
  const [fill, setFill] = keep(false)
  const [entries, setEntries] = useState<readonly Entry[]>([])
  const [picked, setPicked] = useState<string | null>(null)
  const browse = async () => {
    const files = await pickImages()
    if (files && files.length > 0) setEntries((now) => [...now, ...files.map((f) => entry(fileSource(f)))])
  }
  const addOpen = () => setEntries((now) => [...now, ...store.state.docs.map((d) => entry(docSource(d)))])
  const remove = () => {
    setEntries((now) => now.filter((e) => e.key !== picked))
    setPicked(null)
  }
  const run = () => {
    close()
    void photomerge({ layout, sources: entries.map((e) => e.source), blend, vignette, distortion, fill })
  }
  return (
    <DialogFrame title="Photomerge" body="dialog-body photomerge" buttons={{ ok: { label: 'OK', run, disabled: entries.length < 2 } }}>
      <div className="photomerge-layout">
        <span className="dialog-section">Layout</span>
        <Radios<PanoLayout> value={layout} options={LAYOUTS} onChange={setLayout} />
      </div>
      <div className="photomerge-sources">
        <span className="dialog-section">Source Files</span>
        <div className="photomerge-files-row">
          <div className="photomerge-files" role="listbox" aria-label="Source files">
            {entries.length === 0 ? <span className="muted">Browse for images or add the open documents.</span> : null}
            {entries.map((e) => (
              <div key={e.key} role="option" aria-selected={e.key === picked} className={e.key === picked ? 'photomerge-file active' : 'photomerge-file'} onPointerUp={() => setPicked(e.key)}>
                {e.source.name}
              </div>
            ))}
          </div>
          <div className="photomerge-file-buttons">
            <button onPointerUp={() => void browse()}>Browse…</button>
            <button disabled={!picked} onPointerUp={remove}>
              Remove
            </button>
            <button disabled={store.state.docs.length === 0} onPointerUp={addOpen}>
              Add Open Files
            </button>
          </div>
        </div>
        <Check label="Blend Images Together" checked={blend} onChange={setBlend} />
        <Check label="Vignette Removal" checked={vignette} onChange={setVignette} />
        <Check label="Geometric Distortion Correction" checked={distortion} onChange={setDistortion} />
        <Check label="Content-Aware Fill Transparent Areas" checked={fill} onChange={setFill} />
      </div>
    </DialogFrame>
  )
}
