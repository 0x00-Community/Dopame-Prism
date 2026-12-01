import { DocumentSession } from '../../session/session.ts'
import { restoreWorkspace } from '../../state/presets/workspaces.ts'
import { loadUserShapes } from '../../state/presets/customShapes.ts'
import { useEffect, useSyncExternalStore, type ComponentType } from 'react'
import * as actions from '../../actions/index.ts'
import { perf } from '../../platform/perf.ts'
import { checkProtocol } from '../../session/protocol.ts'
import { offerRecovery, watchWorker } from '../../actions/recovery.ts'
import { SCREEN_MODES, store, useApp } from '../../state/store.ts'
import { CpuDisplay } from '../../render/cpu/display.ts'
import { GpuEngine } from '../../render/gpu/device.ts'
import { applyGpuBudget, installGpu, simulateDeviceLoss } from './gpuDevice.ts'
import { chooseTool, MenuBar, OptionsBar, Toolbar, toolForKey } from './chrome.tsx'
import { restoreToolMemory } from './toolDefs.ts'
import { menuShortcut, viewShortcut } from './menus.ts'
import { dialogNavigable } from '../hooks/dialogNav.ts'
import { focusMenuBar } from './menuBar.tsx'
import { isMenuBarKey } from '../widgets/menuKeys.ts'
import { loadShortcutOverrides } from './shortcuts.ts'
import { applyAppearance, loadPrefs } from '../../platform/prefs.ts'
import { deleteSelectedGuide } from '../../actions/guides.ts'
import { cancelDialog } from '../dialogs/index.tsx'
import { loadGradientPresets } from '../../state/presets/gradientPresets.ts'
import { loadBrushPresets } from '../../state/presets/brushPresets.ts'
import { loadBrushTips } from '../../state/presets/brushTips.ts'
import { loadMacros } from '../../actions/macros.ts'
import { ColorPanel, LayersPanel, PropertiesPanel } from '../panels/index.tsx'
import { Viewport } from '../viewport/viewport.tsx'
import { springTools } from '../viewport/gestures/spring.ts'
import { DIALOGS } from '../dialogs/registry.tsx'
import { ColorPickerDialog } from '../dialogs/colorPicker.tsx'
import { CanvasMenu } from './canvasMenu.tsx'
import { FloatingPanel } from './floatingPanel.tsx'
import { floatingPanels } from '../../state/panels.ts'

async function boot(): Promise<void> {
  loadMacros()
  loadGradientPresets()
  loadBrushTips()
  loadBrushPresets()
  store.set({ userShapes: loadUserShapes(), shortcuts: loadShortcutOverrides(), prefs: loadPrefs() })
  applyAppearance(store.state.prefs)
  restoreWorkspace()
  restoreToolMemory()
  DocumentSession.historyLimit = store.state.prefs.historyStates
  DocumentSession.historyBudget = store.state.prefs.historyMemoryMiB * 2 ** 20
  const forceCpu = new URLSearchParams(location.search).has('cpu')
  const engine = forceCpu ? 'CPU display requested (?cpu)' : await GpuEngine.create().catch((error: unknown) => String(error))
  if (typeof engine === 'string') {
    actions.setDisplayFactory((width, height, composite) => new CpuDisplay(width, height, composite))
    store.set({ cpu: true, gpuError: `WebGPU unavailable: ${engine}`, status: `CPU display: ${engine}` })
    console.log(`[editor] cpu display: ${engine}`)
  } else {
    installGpu(engine)
    store.set({ gpuAdapter: engine.info.adapter, status: `WebGPU ready: ${engine.info.adapter}` })
    console.log(`[editor] webgpu ${JSON.stringify(engine.info)}`)
  }
  try {
    const health = (await (await fetch('/health')).json()) as {
      runtime: string
      worker: { state: string; pid?: number; handshake?: { worker_version?: string; simd?: string; threads?: number; memory?: { physical_bytes?: number } } }
    }
    const w = health.worker
    const ram = w.handshake?.memory?.physical_bytes ?? 0
    store.set({ backend: { runtime: health.runtime, worker: w.state === 'ready' ? `${w.handshake?.worker_version ?? '?'} ${w.handshake?.simd ?? ''} ×${w.handshake?.threads ?? '?'}` : w.state, ram } })
    console.log(`[editor] backend ${JSON.stringify(health)}`)
  } catch (error) {
    store.set({ status: `Backend unavailable: ${String(error)}` })
  }
  const params = new URLSearchParams(location.search)
  if (typeof engine !== 'string') applyGpuBudget(engine)
  const probe = params.get('probe')?.split(',').map(Number)
  if (probe?.length === 2 && probe.every(Number.isFinite) && typeof engine !== 'string') engine.probe = { x: probe[0]!, y: probe[1]! }
  if (params.get('prefix') === '0' && typeof engine !== 'string') engine.prefixCache = false
  const delay = params.get('pagedelay')?.split('-').map(Number)
  if (params.has('prefixverify') && typeof engine !== 'string') engine.prefixVerify = true
  if (delay && delay.every((v) => Number.isFinite(v) && v >= 0) && typeof engine !== 'string') engine.pageDelay = [delay[0]!, delay[1] ?? delay[0]!]
  if (params.has('perf')) {
    perf.enableLog(true)
    store.set({ hud: true })
  }
  watchWorker()
  void offerRecovery().catch((error: unknown) => console.log(`[recovery] journal.list failed: ${String(error)}`))
  void checkProtocol()
    .then((drift) => {
      const clean = drift.missing.length === 0 && drift.unknown.length === 0 && drift.blend.length === 0
      if (!clean) console.warn(`[protocol] drift between page and worker ${JSON.stringify(drift)}`)
      else if (params.has('perf')) console.log('[protocol] page ops and blend modes match the worker')
    })
    .catch(() => undefined)
  const size = params.get('new')
  if (size) {
    const [w, h] = size.split('x').map(Number)
    await actions.newDocument('Untitled-1', w || 1920, h || 1080, 'white')
  }
}

const REPEATS = new Set(['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', '[', ']', '{', '}'])

function inField(e: KeyboardEvent): boolean {
  const t = e.target as HTMLElement | null
  return !!t && (t.tagName === 'INPUT' || t.tagName === 'TEXTAREA')
}

function onCanvas(): boolean {
  const focus = document.activeElement
  return !focus || focus === document.body || !!focus.closest('.canvas-wrap')
}

function shortcut(e: KeyboardEvent): boolean {
  const mod = e.metaKey || e.ctrlKey
  const key = e.key.toLowerCase()
  if (key === 'escape' && store.state.menu) {
    store.set({ menu: null })
    return true
  }
  if (key === 'escape' && !store.state.dialog && actions.cancelRunningJob()) return true
  if (store.state.perspCrop && store.state.tool === 'perspectiveCrop') {
    if (key === 'enter') return actions.commitPerspectiveCrop(), true
    if (key === 'escape') return actions.setPerspectiveCrop(null), true
  }
  if (store.state.crop && store.state.tool === 'crop') {
    if (key === 'enter') return actions.commitCrop(), true
    if (key === 'escape') return actions.cancelCrop(), true
  }
  if (store.state.fieldBlur) {
    if (key === 'enter') return actions.commitFieldBlur(), true
    if (key === 'escape') return actions.cancelFieldBlur(), true
  }
  if (store.state.removeDraft && !store.state.removeDraft.live) {
    if (key === 'enter') return actions.commitRemove(), true
    if (key === 'escape') return actions.cancelRemove(), true
  }
  if (store.state.caFill) {
    if (key === 'enter') return actions.commitContentAwareFill(), true
    if (key === 'escape') return actions.cancelContentAwareFill(), true
  }
  if (store.state.perspWarp) {
    if (key === 'enter') return actions.commitPerspectiveWarp(), true
    if (key === 'escape') return actions.cancelPerspectiveWarp(), true
  }
  if (store.state.puppet) {
    if (key === 'enter') return actions.commitPuppetWarp(), true
    if (key === 'escape') return actions.cancelPuppetWarp(), true
  }
  if (store.state.iris) {
    if (key === 'enter') return actions.commitIrisBlur(), true
    if (key === 'escape') return actions.cancelIrisBlur(), true
  }
  if (store.state.tiltShift) {
    if (key === 'enter') return actions.commitTiltShift(), true
    if (key === 'escape') return actions.cancelTiltShift(), true
  }
  if (store.state.warp) {
    if (key === 'enter') return actions.commitWarp(), true
    if (key === 'escape') return actions.cancelWarp(), true
  }
  if (store.state.transform) {
    if (key === 'enter') return actions.commitTransform(), true
    if (key === 'escape') return actions.cancelTransform(), true
  }
  if (store.state.tool === 'rotateView' && key === 'escape' && store.doc?.view.rotation) return actions.resetRotation(), true
  if (mod && key === 'enter' && store.state.activePath) return actions.selectionFromPath(), true
  if ((store.state.tool === 'pen' || store.state.tool === 'curvaturePen') && store.state.penSubpath !== null && (key === 'enter' || key === 'escape')) return actions.penFinish(), true
  const draft = store.state.draft
  if (draft?.kind === 'polygon') {
    if (key === 'enter') return actions.finishPolygon(), true
    if (key === 'escape') return actions.cancelDraft(), true
    if (key === 'backspace' || key === 'delete') {
      if (draft.points.length <= 2) return actions.cancelDraft(), true
      return store.set({ draft: { ...draft, points: draft.points.slice(0, -2) } }), true
    }
  }
  if ((key === 'backspace' || key === 'delete') && !mod && store.state.tool === 'move' && deleteSelectedGuide()) return true
  if (e.ctrlKey && e.altKey && e.code === 'KeyB') return void actions.benchmarkReload(e.shiftKey ? 1 : 10, e.shiftKey), true
  if (e.ctrlKey && e.altKey && e.code === 'KeyG' && store.doc) return void store.doc.verifyComposite(), true
  if (e.ctrlKey && e.altKey && e.shiftKey && e.code === 'KeyL') return simulateDeviceLoss(), true
  if (e.ctrlKey && e.altKey && e.shiftKey && e.code === 'KeyP' && store.doc) return void store.doc.display.checkPrefix?.().then((r) => console.log(`[prefix] ${JSON.stringify(r)}`)), true
  if (e.metaKey && e.altKey && !e.shiftKey && e.code === 'KeyE') return actions.stampSelected(), true
  if (e.shiftKey && !mod && !e.altKey && (e.code === 'F1' || e.code === 'F2')) return actions.stepInterfaceTheme(e.code === 'F1' ? -1 : 1), true
  if (isMenuBarKey(e)) return focusMenuBar(), true
  const command = menuShortcut(e)
  if (command) {
    if (!command.disabled) command.run?.()
    return true
  }
  if (mod) return false
  const arrows: Record<string, [number, number]> = { arrowleft: [-1, 0], arrowright: [1, 0], arrowup: [0, -1], arrowdown: [0, 1] }
  const arrow = arrows[key]
  if (arrow && store.state.tool === 'move') return actions.nudge(arrow[0] * (e.shiftKey ? 10 : 1), arrow[1] * (e.shiftKey ? 10 : 1)), true
  if (key === 'f' && !e.altKey) {
    const at = SCREEN_MODES.indexOf(store.state.screenMode)
    const next = SCREEN_MODES[(at + (e.shiftKey ? SCREEN_MODES.length - 1 : 1)) % SCREEN_MODES.length]!
    return store.set({ screenMode: next }), true
  }
  if (key === 'tab' && !mod && onCanvas()) return store.set((s) => ({ panelsHidden: !s.panelsHidden })), true
  if (key === 'escape' && store.state.screenMode === 'full' && !store.state.dialog) return store.set({ screenMode: 'standard' }), true
  const picked = /^[a-z]$/.test(key) ? toolForKey(key, e.shiftKey) : null
  if (picked) return springTools.press(e.code, store.state.tool, picked, e), chooseTool(picked), true
  if (key === 'x') return actions.swapColors(), true
  if (key === 'q' && store.doc) return actions.toggleQuickMask(), true
  if (key === 'd') return actions.resetColors(), true
  if ((key === 'backspace' || key === 'delete') && store.state.tool === 'directSelect' && store.state.pathAnchor) return actions.deletePathAnchor(), true
  if (key === 'backspace' || key === 'delete') return actions.clearSelection(), true
  if (key === 'escape') {
    store.set({ menu: null })
    if (store.state.dialog) cancelDialog()
    return true
  }
  const brush = store.state.tool === 'eraser' ? store.state.eraser : store.state.brush
  if (key === '[' && e.shiftKey) return actions.adjustBrush({ hardness: brush.hardness - 0.25 }), true
  if (key === ']' && e.shiftKey) return actions.adjustBrush({ hardness: brush.hardness + 0.25 }), true
  if (key === '{') return actions.adjustBrush({ hardness: brush.hardness - 0.25 }), true
  if (key === '}') return actions.adjustBrush({ hardness: brush.hardness + 0.25 }), true
  if (key === '[') return actions.adjustBrush({ size: brush.size < 10 ? brush.size - 1 : brush.size < 100 ? brush.size - 10 : brush.size - 25 }), true
  if (key === ']') return actions.adjustBrush({ size: brush.size < 10 ? brush.size + 1 : brush.size < 100 ? brush.size + 10 : brush.size + 25 }), true
  if (/^[0-9]$/.test(key) && (store.state.tool === 'brush' || store.state.tool === 'eraser')) return actions.adjustBrush({ opacity: key === '0' ? 1 : Number(key) / 10 }), true
  return false
}

function DialogHost({ dialog: Dialog }: { dialog: ComponentType }) {
  return (
    <div className="dialog-host">
      <Dialog />
    </div>
  )
}

function useActiveProfileHash(): string {
  const docs = useApp((s) => s.docs)
  const active = useApp((s) => s.activeDoc)
  const doc = docs.find((d) => d.id === active) ?? null
  return useSyncExternalStore(
    (listener) => (doc ? doc.subscribe(listener) : () => undefined),
    () => doc?.snapshot.color?.profile?.hash ?? '',
  )
}

export function App() {
  const dialog = useApp((s) => s.dialog)
  const Dialog = dialog ? DIALOGS[dialog] : undefined
  const panels = useApp((s) => s.panels)
  const screen = useApp((s) => s.screenMode)
  const hidden = useApp((s) => s.panelsHidden) || screen === 'full'
  const picker = useApp((s) => s.picker !== null)
  const proof = useApp((s) => (s.proofColors ? s.proofSetup : null))
  const cmykProof = useApp((s) => s.cmykProof)
  const gamutWarning = useApp((s) => s.gamutWarning)
  const docs = useApp((s) => s.docs)
  const activeProfile = useActiveProfileHash()
  useEffect(() => {
    actions.syncProof()
  }, [proof, cmykProof, gamutWarning, docs, activeProfile])
  useEffect(() => {
    void boot()
    const key = (e: KeyboardEvent) => {
      if (store.state.picker) return
      if (inField(e) && e.key !== 'Escape') return
      if (e.repeat && !REPEATS.has(e.key)) return
      if (store.state.dialog && e.key !== 'Escape') return
      if (shortcut(e)) e.preventDefault()
    }
    const view = (e: KeyboardEvent) => {
      if (!store.state.dialog || store.state.picker || !dialogNavigable() || !(e.metaKey || e.ctrlKey)) return
      const command = viewShortcut(e)
      if (!command) return
      e.preventDefault()
      e.stopPropagation()
      if (!command.disabled) command.run?.()
    }
    const release = (e: KeyboardEvent) => springTools.release(e.code, e)
    const blur = () => springTools.reset()
    window.addEventListener('keydown', key)
    window.addEventListener('keydown', view, true)
    window.addEventListener('keyup', release)
    window.addEventListener('blur', blur)
    return () => {
      window.removeEventListener('keydown', key)
      window.removeEventListener('keydown', view, true)
      window.removeEventListener('keyup', release)
      window.removeEventListener('blur', blur)
    }
  }, [])
  return (
    <div
      className={`app screen-${screen}`}
      onPointerDown={(e) => {
        const target = e.target as HTMLElement
        if (store.state.menu && !target.closest('.menu-root')) store.set({ menu: null })
      }}
    >
      {screen === 'full' ? null : <MenuBar />}
      {hidden ? null : <OptionsBar />}
      <div className="workspace">
        {hidden ? null : <FloatingPanel />}
        {hidden ? null : <Toolbar />}
        <Viewport />
        {hidden ? null : (
          <div className="dock">
            {panels.color ? <ColorPanel /> : null}
            {panels.properties ? <PropertiesPanel /> : null}
            {panels.layers ? <LayersPanel /> : null}
          </div>
        )}
      </div>
      {Dialog ? <DialogHost dialog={Dialog} /> : null}
      {picker ? <ColorPickerDialog /> : null}
      <CanvasMenu />
    </div>
  )
}
