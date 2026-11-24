import { loadUserShapes } from '../core/customShapes.ts'
import { useEffect, useLayoutEffect, useRef, type ComponentType } from 'react'
import * as actions from '../core/actions.ts'
import { perf } from '../core/perf.ts'
import { checkProtocol } from '../core/protocol.ts'
import { offerRecovery, watchWorker } from '../core/recovery.ts'
import { SCREEN_MODES, store, useApp } from '../core/store.ts'
import { CpuDisplay } from '../cpu/display.ts'
import { GpuEngine } from '../gpu/device.ts'
import { DocGpu } from '../gpu/engine.ts'
import { chooseTool, MenuBar, OptionsBar, Toolbar, toolForKey } from './chrome.tsx'
import { cancelDialog } from './dialogs.tsx'
import { loadGradientPresets } from '../core/gradientPresets.ts'
import { loadBrushPresets } from '../core/brushPresets.ts'
import { loadBrushTips } from '../core/brushTips.ts'
import { loadMacros } from '../core/macros.ts'
import { ColorPanel, LayersPanel, PropertiesPanel } from './panels.tsx'
import { Viewport } from './Viewport.tsx'
import { DIALOGS } from './dialogs/registry.tsx'
import { ColorPickerDialog } from './dialogs/colorPicker.tsx'
import { CanvasMenu } from './CanvasMenu.tsx'
import { FloatingPanel, floatingPanels } from './FloatingPanel.tsx'

async function boot(): Promise<void> {
  loadMacros()
  loadGradientPresets()
  loadBrushTips()
  loadBrushPresets()
  store.set({ userShapes: loadUserShapes() })
  const forceCpu = new URLSearchParams(location.search).has('cpu')
  const engine = forceCpu ? 'CPU display requested (?cpu)' : await GpuEngine.create().catch((error: unknown) => String(error))
  if (typeof engine === 'string') {
    actions.setDisplayFactory((width, height, composite) => new CpuDisplay(width, height, composite))
    store.set({ cpu: true, gpuError: `WebGPU unavailable: ${engine}`, status: `CPU display: ${engine}` })
    console.log(`[editor] cpu display: ${engine}`)
  } else {
    actions.setDisplayFactory((width, height) => new DocGpu(engine, width, height))
    store.set({ gpuAdapter: engine.info.adapter, status: `WebGPU ready: ${engine.info.adapter}` })
    console.log(`[editor] webgpu ${JSON.stringify(engine.info)}`)
  }
  try {
    const health = (await (await fetch('/health')).json()) as { runtime: string; worker: { state: string; pid?: number; handshake?: { worker_version?: string; simd?: string; threads?: number } } }
    const w = health.worker
    store.set({ backend: { runtime: health.runtime, worker: w.state === 'ready' ? `${w.handshake?.worker_version ?? '?'} ${w.handshake?.simd ?? ''} ×${w.handshake?.threads ?? '?'}` : w.state } })
    console.log(`[editor] backend ${JSON.stringify(health)}`)
  } catch (error) {
    store.set({ status: `Backend unavailable: ${String(error)}` })
  }
  const params = new URLSearchParams(location.search)
  const budget = Number(params.get('budget'))
  if (budget > 0 && typeof engine !== 'string') engine.budget = { basePages: Math.max(16, Math.floor(budget * 3)), levelPages: Math.max(16, Math.floor(budget)) }
  const probe = params.get('probe')?.split(',').map(Number)
  if (probe?.length === 2 && probe.every(Number.isFinite) && typeof engine !== 'string') engine.probe = { x: probe[0]!, y: probe[1]! }
  if (params.has('perf')) {
    perf.enableLog(true)
    store.set({ hud: true })
  }
  watchWorker()
  void offerRecovery().catch(() => undefined)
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
  if (store.state.tool === 'pen' && store.state.penSubpath !== null && (key === 'enter' || key === 'escape')) return actions.penFinish(), true
  const draft = store.state.draft
  if (draft?.kind === 'polygon') {
    if (key === 'enter') return actions.finishPolygon(), true
    if (key === 'escape') return actions.cancelDraft(), true
    if (key === 'backspace' || key === 'delete') {
      if (draft.points.length <= 2) return actions.cancelDraft(), true
      return store.set({ draft: { ...draft, points: draft.points.slice(0, -2) } }), true
    }
  }
  if (e.shiftKey && e.code === 'F6' && store.doc?.selection) return store.set({ dialog: 'feather' }), true
  if (e.shiftKey && e.code === 'F5' && store.doc) return store.set({ dialog: 'fill' }), true
  if (e.code === 'F5') return store.set((s) => ({ panels: floatingPanels(s, 'brush', !s.panels.brush) })), true
  if (e.code === 'F12') return actions.revert(), true
  if (e.code === 'F8') return store.set((s) => ({ panels: floatingPanels(s, 'info', !s.panels.info) })), true
  if (mod && key === 't') return actions.beginTransform(), true
  if (e.metaKey && e.altKey && e.code === 'KeyI' && store.doc) return store.set({ dialog: 'imageSize' }), true
  if (e.metaKey && e.altKey && e.shiftKey && e.code === 'KeyC' && store.doc) return actions.beginContentAwareScale(), true
  if (e.metaKey && e.altKey && e.code === 'KeyC' && store.doc) return store.set({ dialog: 'canvasSize' }), true
  if (e.ctrlKey && e.altKey && e.code === 'KeyB') return void actions.benchmarkReload(e.shiftKey ? 1 : 10, e.shiftKey), true
  if (e.ctrlKey && e.altKey && e.code === 'KeyG' && store.doc) return void store.doc.verifyComposite(), true
  if (e.ctrlKey && e.metaKey && key === 'f') return actions.applyLastFilter(), true
  if (mod) {
    if (e.code === 'KeyZ' && e.altKey && !e.shiftKey) return actions.toggleLastState(), true
    if (key === 'z' && e.shiftKey) return actions.redo(), true
    if (key === 'z') return actions.undo(), true
    if (key === 'n' && e.shiftKey) return actions.newLayer(), true
    if (key === 'n') return store.set({ dialog: 'new' }), true
    if (key === 'o') return void actions.openImage(), true
    if (e.code === 'KeyW' && e.shiftKey && e.altKey) return void actions.exportImage('png'), true
    if (key === 's' && e.shiftKey) return void actions.exportImage('psd'), true
    if (e.code === 'KeyE' && e.shiftKey && e.altKey) return actions.stampVisible(), true
    if (e.code === 'KeyE' && e.altKey) return actions.stampSelected(), true
    if (key === 'e' && e.shiftKey) return actions.mergeVisible(), true
    if (key === 'e') return actions.mergeDown(), true
    if (key === 'j') return actions.layerViaCopy(e.shiftKey), true
    if (e.code === 'BracketRight') return actions.arrangeLayer(e.shiftKey ? 'front' : 'forward'), true
    if (e.code === 'BracketLeft') return actions.arrangeLayer(e.shiftKey ? 'back' : 'backward'), true
    if (key === 'c' && e.shiftKey && !e.altKey) return void actions.copySelection(true), true
    if (key === 'c' && !e.altKey) return void actions.copySelection(), true
    if (key === 'x' && e.shiftKey) return actions.openLiquify(), true
    if (key === 'x') return void actions.cutSelection(), true
    if (e.code === 'KeyV' && e.shiftKey && e.altKey) return actions.paste('into'), true
    if (e.code === 'KeyV' && e.shiftKey) return actions.paste('in_place'), true
    if (key === 'v') return actions.paste(), true
    if (e.code === 'KeyG' && e.altKey) return actions.toggleClippingMask(), true
    if (key === 'g' && e.shiftKey) return actions.ungroupLayer(), true
    if (key === 'g') return actions.groupLayer(), true
    if (key === 'f' && e.shiftKey && store.doc) return store.set({ dialog: 'fade' }), true
    if (e.code === 'KeyW' && e.altKey && !e.shiftKey) return actions.closeAll(), true
    if (key === 'w') return actions.closeDocument(), true
    if (e.code === 'Comma') return actions.hideLayers(), true
    if (e.code === 'KeyA' && e.altKey && !e.shiftKey) return actions.selectAllLayers(), true
    if (key === 'a' && e.shiftKey && store.doc) return store.set({ dialog: 'cameraRaw' }), true
    if (e.code === 'KeyR' && e.altKey && !e.shiftKey && store.doc?.selection) return store.set({ dialog: 'selectAndMask' }), true
    if (key === 'r' && e.shiftKey && store.doc) return store.set({ dialog: 'lensCorrection' }), true
    if (key === 'a') return actions.selectAll(), true
    if (key === 'd' && !e.shiftKey) return actions.deselect(), true
    if (key === 'd' && e.shiftKey) return actions.reselect(), true
    if (key === 'i' && e.shiftKey) return actions.invertSelection(), true
    if (key === 'i' && store.doc) return actions.applyAdjust({ kind: 'invert', params: {} }), true
    if (key === 'u' && e.shiftKey && store.doc) return actions.applyAdjust({ kind: 'desaturate', params: {} }), true
    if (key === 'u' && store.doc) return store.set({ dialog: 'hueSaturation' }), true
    if (e.code === 'KeyB' && e.shiftKey && e.altKey && store.doc) return store.set({ dialog: 'blackWhite' }), true
    if (key === 'b' && e.shiftKey && store.doc) return actions.autoAdjust('color'), true
    if (key === 'b' && !e.shiftKey && !e.altKey && store.doc) return store.set({ dialog: 'colorBalance' }), true
    if (e.code === 'KeyL' && e.shiftKey && e.altKey && store.doc) return actions.autoAdjust('contrast'), true
    if (key === 'l' && e.shiftKey && store.doc) return actions.autoAdjust('tone'), true
    if (key === 'l' && store.doc) return store.set({ dialog: 'levels' }), true
    if (key === 'm' && store.doc) return store.set({ dialog: 'curves' }), true
    if (key === 'r') return store.set({ rulers: !store.state.rulers }), true
    if (e.code === 'Semicolon' && e.shiftKey) return store.set({ snap: !store.state.snap }), true
    if (e.code === 'Semicolon' && e.altKey) return store.set({ lockGuides: !store.state.lockGuides }), true
    if (e.code === 'Semicolon') return store.set({ showGuides: !store.state.showGuides }), true
    if (e.code === 'Quote') return store.set({ showGrid: !store.state.showGrid }), true
    if (key === '0') return actions.fit(), true
    if (key === '1') return actions.actualPixels(), true
    if (key === '=' || key === '+') return actions.zoomAt(2), true
    if (key === '-') return actions.zoomAt(0.5), true
    if (key === 'backspace') return actions.fillSelection('bg'), true
    return false
  }
  if (e.altKey && key === 'backspace') return actions.fillSelection('fg'), true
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
  if (picked) return chooseTool(picked), true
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
  const host = useRef<HTMLDivElement>(null)
  useLayoutEffect(() => {
    const box = host.current?.querySelector<HTMLElement>('.dialog')
    if (!box) return
    box.setAttribute('role', 'dialog')
    box.setAttribute('aria-modal', 'true')
    const title = box.querySelector('.dialog-title')?.textContent?.trim()
    if (title) box.setAttribute('aria-label', title)
  })
  return (
    <div ref={host} className="dialog-host">
      <Dialog />
    </div>
  )
}

export function App() {
  const dialog = useApp((s) => s.dialog)
  const Dialog = dialog ? DIALOGS[dialog] : undefined
  const panels = useApp((s) => s.panels)
  const screen = useApp((s) => s.screenMode)
  const hidden = useApp((s) => s.panelsHidden) || screen === 'full'
  const picker = useApp((s) => s.picker !== null)
  useEffect(() => {
    void boot()
    const key = (e: KeyboardEvent) => {
      if (store.state.picker) return
      if (inField(e) && e.key !== 'Escape') return
      if (e.repeat && !REPEATS.has(e.key)) return
      if (store.state.dialog && e.key !== 'Escape') return
      if (shortcut(e)) e.preventDefault()
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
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
