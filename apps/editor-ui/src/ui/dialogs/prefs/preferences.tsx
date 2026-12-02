import { useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { viewport } from '../../../platform/viewport.ts'
import { applyAppearance, checkerOf, MAX_HISTORY_MIB, savePrefs, THEMES, UI_FONTS } from '../../../platform/prefs.ts'
import type { GridColors, GridSize, OtherCursor, PaintingCursor, Preferences, UiFont } from '../../../platform/prefs.ts'
import { store, useApp } from '../../../state/store.ts'
import { Check, Dropdown, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame, Radios } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'
import { formatBytes } from '../../../model/memory.ts'
import { DocumentSession } from '../../../session/session.ts'
import { applyGpuBudget, gpuBudgetFor } from '../../app/gpuDevice.ts'

type Page = 'interface' | 'tools' | 'performance' | 'cursors' | 'transparency'

const PAGES: readonly { id: Page; label: string }[] = [
  { id: 'interface', label: 'Interface' },
  { id: 'tools', label: 'Tools' },
  { id: 'performance', label: 'Performance' },
  { id: 'cursors', label: 'Cursors' },
  { id: 'transparency', label: 'Transparency & Gamut' },
]

function CheckerSample({ prefs }: { prefs: Preferences }) {
  const c = checkerOf(prefs)
  const shade = (v: number) => `rgb(${Math.round(v * 255)},${Math.round(v * 255)},${Math.round(v * 255)})`
  const cell = Math.max(c.cell, 1)
  const style =
    c.cell <= 0
      ? { background: shade(c.light) }
      : {
          backgroundColor: shade(c.light),
          backgroundImage: `linear-gradient(45deg, ${shade(c.dark)} 25%, transparent 25%, transparent 75%, ${shade(c.dark)} 75%), linear-gradient(45deg, ${shade(c.dark)} 25%, transparent 25%, transparent 75%, ${shade(c.dark)} 75%)`,
          backgroundSize: `${cell * 2}px ${cell * 2}px`,
          backgroundPosition: `0 0, ${cell}px ${cell}px`,
        }
  return <span className="prefs-checker" style={style} aria-hidden="true" />
}

export function PreferencesDialog() {
  const saved = useApp((s) => s.prefs)
  const ram = useApp((s) => s.backend?.ram ?? 0)
  const keep = useDialogValues()
  const [draft, setDraft] = keep<Preferences>(saved)
  const [page, setPage] = useState<Page>('interface')
  const set = (patch: Partial<Preferences>) => {
    const next = { ...draft, ...patch }
    setDraft(next)
    if (patch.theme !== undefined || patch.uiFont !== undefined) applyAppearance(next)
  }
  const cancel = () => {
    applyAppearance(saved)
    store.set({ dialog: null })
  }
  const autoBudget = DocumentSession.automaticHistoryBudget
  const ok = () => {
    savePrefs(draft)
    applyAppearance(draft)
    store.set({ prefs: draft, dialog: null })
    if (draft.historyStates !== saved.historyStates || draft.historyMemoryMiB !== saved.historyMemoryMiB) void actions.configureHistory(draft.historyStates, draft.historyMemoryMiB)
    if (draft.gpuMemory !== saved.gpuMemory) applyGpuBudget()
    viewport.invalidate()
  }
  return (
    <DialogFrame title="Preferences" className="prefs-dialog" body="dialog-body prefs-body" buttons={{ ok, cancel }}>
      <div className="prefs-nav" role="tablist" aria-label="Preference pages">
        {PAGES.map((p) => (
          <span key={p.id} role="tab" aria-selected={page === p.id} className={page === p.id ? 'prefs-tab active' : 'prefs-tab'} onPointerDown={() => setPage(p.id)}>
            {p.label}
          </span>
        ))}
      </div>
      <div className="prefs-page" role="tabpanel">
        {page === 'interface' ? (
          <>
            <span className="dialog-section">Appearance</span>
            <div className="prefs-row">
              <span className="muted">Color Theme:</span>
              <div className="theme-swatches" role="radiogroup" aria-label="Color Theme">
                {THEMES.map((t) => (
                  <span
                    key={t.id}
                    role="radio"
                    tabIndex={0}
                    aria-checked={draft.theme === t.id}
                    aria-label={t.label}
                    title={t.label}
                    className={draft.theme === t.id ? 'theme-swatch active' : 'theme-swatch'}
                    style={{ background: t.panel }}
                    onPointerDown={() => set({ theme: t.id })}
                    onKeyDown={(e) => {
                      if (e.key === 'Enter' || e.key === ' ') set({ theme: t.id })
                    }}
                  />
                ))}
              </div>
            </div>
            <span className="muted prefs-hint">⇧F1 darker, ⇧F2 lighter. The Default pasteboard follows the theme.</span>
            <span className="dialog-section">Text</span>
            <div className="prefs-row">
              <span className="muted">UI Font Size:</span>
              <Dropdown<UiFont>
                value={draft.uiFont}
                options={UI_FONTS.map(([id, label]) => ({ id, label }))}
                width={120}
                onChange={(uiFont) => set({ uiFont })}
              />
            </div>
            <span className="muted prefs-hint">Panels, menus and dialogs; the canvas zoom is not affected.</span>
          </>
        ) : null}
        {page === 'tools' ? (
          <>
            <span className="dialog-section">Options</span>
            <Check label="Zoom with Scroll Wheel" checked={draft.wheelZoom} onChange={(wheelZoom) => set({ wheelZoom })} />
            <span className="muted prefs-hint">When on, the wheel zooms and ⌘ / ⌥ + wheel scrolls; when off, the other way round.</span>
          </>
        ) : null}
        {page === 'performance' ? (
          <>
            <span className="dialog-section">Memory Usage</span>
            <div className="prefs-row">
              <span className="muted">Available RAM:</span>
              <span className="muted">{ram > 0 ? formatBytes(ram) : 'unknown'}</span>
            </div>
            <div className="prefs-row">
              <span className="muted">GPU Cache:</span>
              <NumberField label="GPU cache share of RAM" value={draft.gpuMemory} min={5} max={75} width={48} unit="%" onChange={(gpuMemory) => set({ gpuMemory })} />
              <span className="muted">{formatBytes(gpuBudgetFor(draft.gpuMemory))}</span>
            </div>
            <span className="muted prefs-hint">The share of RAM for document pages on the GPU, shared by all open documents; background documents give theirs back first.</span>
            <span className="dialog-section">History &amp; Cache</span>
            <div className="prefs-row">
              <span className="muted">History States:</span>
              <NumberField label="History States" value={draft.historyStates} min={1} max={1000} width={64} onChange={(historyStates) => set({ historyStates })} />
            </div>
            <div className="prefs-row">
              <span className="muted">History Memory:</span>
              <NumberField label="History Memory" value={draft.historyMemoryMiB} min={0} max={MAX_HISTORY_MIB} width={64} unit="MiB" onChange={(historyMemoryMiB) => set({ historyMemoryMiB })} />
            </div>
            <span className="muted prefs-hint">
              Older steps are dropped from every document’s History, and their memory freed, when either limit is passed. 0 MiB is automatic{autoBudget > 0 ? ` (${formatBytes(autoBudget)} on this machine)` : ''}. The newest step and the History Brush source are always kept.
            </span>
          </>
        ) : null}
        {page === 'cursors' ? (
          <div className="prefs-columns">
            <div>
              <span className="dialog-section">Painting Cursors</span>
              <Radios<PaintingCursor>
                value={draft.paintingCursor}
                options={[
                  { id: 'standard', label: 'Standard' },
                  { id: 'precise', label: 'Precise' },
                  { id: 'normal', label: 'Normal Brush Tip' },
                  { id: 'full', label: 'Full Size Brush Tip' },
                ]}
                onChange={(paintingCursor) => set({ paintingCursor })}
              />
              <Check
                label="Show Crosshair in Brush Tip"
                checked={draft.crosshairInTip}
                disabled={draft.paintingCursor === 'standard' || draft.paintingCursor === 'precise'}
                onChange={(crosshairInTip) => set({ crosshairInTip })}
              />
            </div>
            <div>
              <span className="dialog-section">Other Cursors</span>
              <Radios<OtherCursor>
                value={draft.otherCursor}
                options={[
                  { id: 'standard', label: 'Standard' },
                  { id: 'precise', label: 'Precise' },
                ]}
                onChange={(otherCursor) => set({ otherCursor })}
              />
            </div>
          </div>
        ) : null}
        {page === 'transparency' ? (
          <>
            <span className="dialog-section">Transparency Settings</span>
            <div className="prefs-row">
              <span className="muted">Grid Size:</span>
              <Dropdown<GridSize>
                value={draft.gridSize}
                options={[
                  { id: 'none', label: 'None' },
                  { id: 'small', label: 'Small' },
                  { id: 'medium', label: 'Medium' },
                  { id: 'large', label: 'Large' },
                ]}
                width={120}
                onChange={(gridSize) => set({ gridSize })}
              />
              <CheckerSample prefs={draft} />
            </div>
            <div className="prefs-row">
              <span className="muted">Grid Colors:</span>
              <Dropdown<GridColors>
                value={draft.gridColors}
                options={[
                  { id: 'light', label: 'Light' },
                  { id: 'medium', label: 'Medium' },
                  { id: 'dark', label: 'Dark' },
                ]}
                width={120}
                onChange={(gridColors) => set({ gridColors })}
              />
            </div>
          </>
        ) : null}
      </div>
    </DialogFrame>
  )
}
