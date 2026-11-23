import { useEffect } from 'react'
import * as actions from '../core/actions.ts'
import { perf } from '../core/perf.ts'
import { checkProtocol } from '../core/protocol.ts'
import { offerRecovery, watchWorker } from '../core/recovery.ts'
import { store, useApp } from '../core/store.ts'
import { CpuDisplay } from '../cpu/display.ts'
import { GpuEngine } from '../gpu/device.ts'
import { DocGpu } from '../gpu/engine.ts'
import { AboutDialog, chooseTool, MenuBar, NewDocumentDialog, OptionsBar, Toolbar, toolForKey } from './chrome.tsx'
import {
  BrightnessContrastDialog,
  CanvasSizeDialog,
  CompatDialog,
  CurvesDialog,
  FeatherDialog,
  LoadSelectionDialog,
  SaveSelectionDialog,
  ColorRangeDialog,
  ModifySelectionDialog,
  StrokeSelectionDialog,
  GaussianBlurDialog,
  HueSaturationDialog,
  ImageSizeDialog,
  LevelsDialog,
  PosterizeDialog,
  ExposureDialog,
  VibranceDialog,
  ColorBalanceDialog,
  BlackWhiteDialog,
  GradientMapDialog,
  RecoverDialog,
  ThresholdDialog,
  UnsharpMaskDialog,
  AddNoiseDialog,
  NewGuideDialog,
  FillDialog,
  TrimDialog,
  BoxBlurDialog,
  MotionBlurDialog,
  HighPassDialog,
  PhotoFilterDialog,
  FadeDialog,
  ChannelMixerDialog,
  SelectiveColorDialog,
  ReplaceColorDialog,
  MosaicDialog,
  CrystallizeDialog,
  MedianDialog,
  WindDialog,
  OffsetDialog,
  DustScratchesDialog,
  TraceContourDialog,
  TilesDialog,
  CustomFilterDialog,
  FibersDialog,
  HsbHslDialog,
  PointillizeDialog,
  WaveDialog,
  ZigZagDialog,
  ExtremeDialog,
  EmbossDialog,
  TwirlDialog,
  PinchDialog,
  SpherizeDialog,
  PolarDialog,
  RippleDialog,
  cancelDialog,
} from './dialogs.tsx'
import { LayerStyleDialog } from './layerStyle.tsx'
import { NewActionDialog } from './actionsPanel.tsx'
import { loadMacros } from '../core/macros.ts'
import { ColorPanel, HistoryPanel, LayersPanel, PropertiesPanel } from './panels.tsx'
import { NavigatorPanel } from './NavigatorPanel.tsx'
import { InfoPanel } from './InfoPanel.tsx'
import { HistogramPanel } from './HistogramPanel.tsx'
import { Viewport } from './Viewport.tsx'

async function boot(): Promise<void> {
  loadMacros()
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

function inField(e: KeyboardEvent): boolean {
  const t = e.target as HTMLElement | null
  return !!t && (t.tagName === 'INPUT' || t.tagName === 'TEXTAREA')
}

function shortcut(e: KeyboardEvent): boolean {
  const mod = e.metaKey || e.ctrlKey
  const key = e.key.toLowerCase()
  if (store.state.crop && store.state.tool === 'crop') {
    if (key === 'enter') return actions.commitCrop(), true
    if (key === 'escape') return actions.cancelCrop(), true
  }
  if (store.state.transform) {
    if (key === 'enter') return actions.commitTransform(), true
    if (key === 'escape') return actions.cancelTransform(), true
  }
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
  if (e.code === 'F8') return store.set((s) => ({ panels: { ...s.panels, info: !s.panels.info } })), true
  if (mod && key === 't') return actions.beginTransform(), true
  if (e.metaKey && e.altKey && e.code === 'KeyI' && store.doc) return store.set({ dialog: 'imageSize' }), true
  if (e.metaKey && e.altKey && e.code === 'KeyC' && store.doc) return store.set({ dialog: 'canvasSize' }), true
  if (e.ctrlKey && e.altKey && e.code === 'KeyB') return void actions.benchmarkReload(e.shiftKey ? 1 : 10, e.shiftKey), true
  if (e.ctrlKey && e.altKey && e.code === 'KeyG' && store.doc) return void store.doc.verifyComposite(), true
  if (mod) {
    if (key === 'z' && e.shiftKey) return actions.redo(), true
    if (key === 'z') return actions.undo(), true
    if (key === 'n' && e.shiftKey) return actions.newLayer(), true
    if (key === 'n') return store.set({ dialog: 'new' }), true
    if (key === 'o') return void actions.openImage(), true
    if (key === 'w' && e.shiftKey && e.altKey) return void actions.exportImage('png'), true
    if (key === 's' && e.shiftKey) return void actions.exportImage('psd'), true
    if (key === 'e' && e.shiftKey) return actions.mergeVisible(), true
    if (key === 'e') return actions.mergeDown(), true
    if (key === 'j') return actions.layerViaCopy(e.shiftKey), true
    if (e.code === 'BracketRight') return actions.arrangeLayer(e.shiftKey ? 'front' : 'forward'), true
    if (e.code === 'BracketLeft') return actions.arrangeLayer(e.shiftKey ? 'back' : 'backward'), true
    if (key === 'c' && e.shiftKey && !e.altKey) return void actions.copySelection(true), true
    if (key === 'c' && !e.altKey) return void actions.copySelection(), true
    if (key === 'x') return void actions.cutSelection(), true
    if (key === 'v') return actions.paste(), true
    if (key === 'g' && e.altKey) return actions.toggleClippingMask(), true
    if (key === 'g' && e.shiftKey) return actions.ungroupLayer(), true
    if (key === 'g') return actions.groupLayer(), true
    if (key === 'f' && e.shiftKey && store.doc) return store.set({ dialog: 'fade' }), true
    if (key === 'w') return actions.closeDocument(), true
    if (key === 'a') return actions.selectAll(), true
    if (key === 'd' && !e.shiftKey) return actions.deselect(), true
    if (key === 'd' && e.shiftKey) return actions.reselect(), true
    if (key === 'i' && e.shiftKey) return actions.invertSelection(), true
    if (key === 'i' && store.doc) return actions.applyAdjust({ kind: 'invert', params: {} }), true
    if (key === 'u' && e.shiftKey && store.doc) return actions.applyAdjust({ kind: 'desaturate', params: {} }), true
    if (key === 'u' && store.doc) return store.set({ dialog: 'hueSaturation' }), true
    if (key === 'b' && e.shiftKey && e.altKey && store.doc) return store.set({ dialog: 'blackWhite' }), true
    if (key === 'b' && e.shiftKey && store.doc) return actions.autoAdjust('color'), true
    if (key === 'b' && !e.shiftKey && !e.altKey && store.doc) return store.set({ dialog: 'colorBalance' }), true
    if (key === 'l' && e.shiftKey && e.altKey && store.doc) return actions.autoAdjust('contrast'), true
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

export function App() {
  const dialog = useApp((s) => s.dialog)
  const panels = useApp((s) => s.panels)
  useEffect(() => {
    void boot()
    const key = (e: KeyboardEvent) => {
      if (inField(e) || e.repeat) return
      if (store.state.dialog && e.key !== 'Escape') return
      if (shortcut(e)) e.preventDefault()
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [])
  return (
    <div
      className="app"
      onPointerDown={(e) => {
        const target = e.target as HTMLElement
        if (store.state.menu && !target.closest('.menubar')) store.set({ menu: null })
        if (store.state.flyout && !target.closest('.tool-slot')) store.set({ flyout: null })
      }}
    >
      <MenuBar />
      <OptionsBar />
      <div className="workspace">
        <Toolbar />
        <Viewport />
        <div className="dock">
          {panels.navigator ? <NavigatorPanel /> : null}
          {panels.info ? <InfoPanel /> : null}
          {panels.histogram ? <HistogramPanel /> : null}
          {panels.color ? <ColorPanel /> : null}
          {panels.properties ? <PropertiesPanel /> : null}
          {panels.layers ? <LayersPanel /> : null}
          {panels.history ? <HistoryPanel /> : null}
        </div>
      </div>
      {dialog === 'new' ? <NewDocumentDialog /> : null}
      {dialog === 'about' ? <AboutDialog /> : null}
      {dialog === 'imageSize' ? <ImageSizeDialog /> : null}
      {dialog === 'canvasSize' ? <CanvasSizeDialog /> : null}
      {dialog === 'feather' ? <FeatherDialog /> : null}
      {dialog === 'saveSelection' ? <SaveSelectionDialog /> : null}
      {dialog === 'colorRange' ? <ColorRangeDialog /> : null}
      {dialog === 'modifySelection' ? <ModifySelectionDialog /> : null}
      {dialog === 'strokeSelection' ? <StrokeSelectionDialog /> : null}
      {dialog === 'loadSelection' ? <LoadSelectionDialog /> : null}
      {dialog === 'levels' ? <LevelsDialog /> : null}
      {dialog === 'hueSaturation' ? <HueSaturationDialog /> : null}
      {dialog === 'threshold' ? <ThresholdDialog /> : null}
      {dialog === 'curves' ? <CurvesDialog /> : null}
      {dialog === 'brightnessContrast' ? <BrightnessContrastDialog /> : null}
      {dialog === 'posterize' ? <PosterizeDialog /> : null}
      {dialog === 'exposure' ? <ExposureDialog /> : null}
      {dialog === 'vibrance' ? <VibranceDialog /> : null}
      {dialog === 'colorBalance' ? <ColorBalanceDialog /> : null}
      {dialog === 'blackWhite' ? <BlackWhiteDialog /> : null}
      {dialog === 'gradientMap' ? <GradientMapDialog /> : null}
      {dialog === 'gaussianBlur' ? <GaussianBlurDialog /> : null}
      {dialog === 'unsharpMask' ? <UnsharpMaskDialog /> : null}
      {dialog === 'addNoise' ? <AddNoiseDialog /> : null}
      {dialog === 'newGuide' ? <NewGuideDialog /> : null}
      {dialog === 'fill' ? <FillDialog /> : null}
      {dialog === 'trim' ? <TrimDialog /> : null}
      {dialog === 'boxBlur' ? <BoxBlurDialog /> : null}
      {dialog === 'motionBlur' ? <MotionBlurDialog /> : null}
      {dialog === 'highPass' ? <HighPassDialog /> : null}
      {dialog === 'photoFilter' ? <PhotoFilterDialog /> : null}
      {dialog === 'fade' ? <FadeDialog /> : null}
      {dialog === 'newAction' ? <NewActionDialog /> : null}
      {dialog === 'channelMixer' ? <ChannelMixerDialog /> : null}
      {dialog === 'selectiveColor' ? <SelectiveColorDialog /> : null}
      {dialog === 'replaceColor' ? <ReplaceColorDialog /> : null}
      {dialog === 'mosaic' ? <MosaicDialog /> : null}
      {dialog === 'crystallize' ? <CrystallizeDialog /> : null}
      {dialog === 'median' ? <MedianDialog /> : null}
      {dialog === 'wind' ? <WindDialog /> : null}
      {dialog === 'offset' ? <OffsetDialog /> : null}
      {dialog === 'dustScratches' ? <DustScratchesDialog /> : null}
      {dialog === 'traceContour' ? <TraceContourDialog /> : null}
      {dialog === 'tiles' ? <TilesDialog /> : null}
      {dialog === 'custom' ? <CustomFilterDialog /> : null}
      {dialog === 'fibers' ? <FibersDialog /> : null}
      {dialog === 'hsbHsl' ? <HsbHslDialog /> : null}
      {dialog === 'pointillize' ? <PointillizeDialog /> : null}
      {dialog === 'wave' ? <WaveDialog /> : null}
      {dialog === 'zigzag' ? <ZigZagDialog /> : null}
      {dialog === 'minimum' ? <ExtremeDialog kind="minimum" /> : null}
      {dialog === 'maximum' ? <ExtremeDialog kind="maximum" /> : null}
      {dialog === 'emboss' ? <EmbossDialog /> : null}
      {dialog === 'twirl' ? <TwirlDialog /> : null}
      {dialog === 'pinch' ? <PinchDialog /> : null}
      {dialog === 'spherize' ? <SpherizeDialog /> : null}
      {dialog === 'polar' ? <PolarDialog /> : null}
      {dialog === 'ripple' ? <RippleDialog /> : null}
      {dialog === 'compat' ? <CompatDialog /> : null}
      {dialog === 'recover' ? <RecoverDialog /> : null}
      {dialog === 'layerStyle' ? <LayerStyleDialog /> : null}
    </div>
  )
}
