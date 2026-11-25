import { flipClone, resetCloneXf, selectCloneSlot, setCloneOffset, setCloneXf, slotState } from '../../state/cloneSource.ts'
import { store, useApp, type CloneOverlay } from '../../state/store.ts'
import { Check, Icon, NumberField, Panel } from '../widgets/widgets.tsx'

function SourceButtons() {
  const active = useApp((s) => s.cloneSlot)
  useApp((s) => s.cloneSlots)
  useApp((s) => s.cloneSource)
  return (
    <div className="clone-slots" role="radiogroup" aria-label="Clone sources">
      {[0, 1, 2, 3, 4].map((i) => {
        const st = slotState(i)
        return (
          <button
            key={i}
            role="radio"
            aria-checked={i === active}
            aria-label={`Clone source ${i + 1}`}
            className={i === active ? 'clone-slot active' : st ? 'clone-slot set' : 'clone-slot'}
            title={st?.source ? `Clone source ${i + 1}: ${st.source.x}, ${st.source.y}` : `Clone source ${i + 1} (⌥-click with the Clone Stamp to define it)`}
            onClick={() => selectCloneSlot(i)}
          >
            <Icon name="stamp" size={16} />
          </button>
        )
      })}
    </div>
  )
}

function CloneSourcePage() {
  const source = useApp((s) => s.cloneSource)
  const offset = useApp((s) => s.cloneOffset)
  const xf = useApp((s) => s.cloneXf)
  const slot = useApp((s) => s.cloneSlot)
  return (
    <div className="clone-source-page">
      <SourceButtons />
      <div className="clone-source-note muted">{source ? `Source ${slot + 1}: ${source.x}, ${source.y}` : '⌥-click with the Clone Stamp or Healing Brush to define a source'}</div>
      <div className="clone-grid">
        <span className="clone-label">Offset:</span>
        <span className="clone-axis">X:</span>
        <NumberField label="Offset X" value={offset?.[0] ?? 0} min={-30000} max={30000} width={64} disabled={!source} onChange={(v) => setCloneOffset(v, offset?.[1] ?? 0)} />
        <span className="muted">px</span>
        <span className="clone-axis">Y:</span>
        <NumberField label="Offset Y" value={offset?.[1] ?? 0} min={-30000} max={30000} width={64} disabled={!source} onChange={(v) => setCloneOffset(offset?.[0] ?? 0, v)} />
        <span className="muted">px</span>
        <span className="clone-label" />
        <span className="clone-axis">W:</span>
        <NumberField label="Width scale" value={xf.scaleX} min={-1000} max={1000} step={0.1} width={64} onChange={(v) => v !== 0 && setCloneXf({ scaleX: v })} />
        <span className="muted">%</span>
        <span className="clone-axis">H:</span>
        <NumberField label="Height scale" value={xf.scaleY} min={-1000} max={1000} step={0.1} width={64} onChange={(v) => v !== 0 && setCloneXf({ scaleY: v })} />
        <span className="muted">%</span>
      </div>
      <div className="clone-row">
        <button
          className={xf.link ? 'icon-button on' : 'icon-button'}
          aria-pressed={xf.link}
          aria-label="Maintain aspect ratio"
          title="Maintain aspect ratio"
          onClick={() => setCloneXf({ link: !xf.link })}
        >
          <Icon name="link" size={14} />
        </button>
        <span className="clone-axis">∠</span>
        <NumberField label="Rotation" value={xf.angle} min={-180} max={180} step={0.1} width={64} onChange={(v) => setCloneXf({ angle: v })} />
        <span className="muted">°</span>
        <button className="icon-button" aria-label="Flip horizontal" title="Flip horizontal" onClick={() => flipClone('x')}>
          <Icon name="swap" size={14} />
        </button>
        <button className="icon-button flip-v" aria-label="Flip vertical" title="Flip vertical" onClick={() => flipClone('y')}>
          <Icon name="swap" size={14} />
        </button>
        <button className="icon-button" aria-label="Reset transform" title="Reset transform" onClick={resetCloneXf}>
          <Icon name="undo" size={14} />
        </button>
      </div>
      <OverlayOptions />
    </div>
  )
}

function OverlayOptions() {
  const ov = useApp((s) => s.cloneOverlay)
  const set = (patch: Partial<CloneOverlay>) => store.set((s) => ({ cloneOverlay: { ...s.cloneOverlay, ...patch } }))
  return (
    <div className="clone-overlay">
      <div className="clone-overlay-row">
        <Check label="Show Overlay" checked={ov.show} onChange={(show) => set({ show })} />
        <span className="grow" />
        <span className="muted">Opacity:</span>
        <NumberField label="Overlay opacity" value={ov.opacity} min={1} max={100} width={48} disabled={!ov.show} onChange={(opacity) => set({ opacity })} />
        <span className="muted">%</span>
      </div>
      <div className="clone-overlay-row">
        <Check label="Clipped" checked={ov.clipped} disabled={!ov.show} onChange={(clipped) => set({ clipped })} />
        <Check label="Auto Hide" checked={ov.autoHide} disabled={!ov.show} onChange={(autoHide) => set({ autoHide })} />
        <Check label="Invert" checked={ov.invert} disabled={!ov.show} onChange={(invert) => set({ invert })} />
      </div>
    </div>
  )
}

export function CloneSourcePanel() {
  return <Panel id="cloneSource" tabs={['Clone Source']} pages={[<CloneSourcePage key="cs" />]} />
}
