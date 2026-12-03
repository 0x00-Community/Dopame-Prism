import { cloneMatrix, type CloneMatrix } from '../../../state/cloneSource.ts'
import * as actions from '../../../actions/index.ts'
import { viewport } from '../../../platform/viewport.ts'
import { effectiveLocks } from '../../../model/layerTree.ts'
import { perf } from '../../../platform/perf.ts'
import type { LockName } from '../../../model/types.ts'
import type { DisplayBackend } from '../../../model/display.ts'
import { store } from '../../../state/store.ts'
import { tipOf } from '../../../state/presets/brushTips.ts'
import { brushTexture } from '../../../paint/brushTexture.ts'
import { bitOf, grayOf, nearestPaletteColor } from '../../../model/color.ts'
import { jitterColor } from '../../../paint/colorDynamics.ts'
import { DabPath, DabShaper, ScatterDabs, hasDynamics, isPenEvent, penOf, posed, wireShapes } from '../../../paint/dabs.ts'
import { SYMMETRY_TOOLS, SymmetryDabs } from '../../../paint/symmetry.ts'
import { dualModeIndex } from '../../../paint/dualBrush.ts'
import { BLEND_INDEX } from '../../../model/types.ts'
import { samplesOf, toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'
import { concatBytes } from '../../../formats/bytes.ts'
import { notify } from '../../../state/notify.ts'

type ToningTool = 'dodge' | 'burn' | 'sponge' | 'blur' | 'sharpen' | 'smudge' | 'mixer'

type StrokeInk = Pick<DisplayBackend, 'beginStroke' | 'recolorStroke' | 'addDabs' | 'addDualDabs' | 'endStroke'>

const unseenInk = (w: number, h: number): StrokeInk => ({ beginStroke: () => {}, recolorStroke: () => {}, addDabs: () => {}, addDualDabs: () => {}, endStroke: async () => ({ x: 0, y: 0, w, h }) })

export const BRUSH_TOOLS = ['brush', 'pencil', 'colorReplace', 'patternStamp', 'eraser', 'cloneStamp', 'historyBrush', 'healing', 'spotHealing'] as const
export type BrushTool = (typeof BRUSH_TOOLS)[number]
export const isBrushTool = (tool: string): tool is BrushTool => (BRUSH_TOOLS as readonly string[]).includes(tool)
export type PaintTool = BrushTool | ToningTool

export function paintGuard(ctx: GestureContext, toning: boolean): boolean {
  const { e, d, active, start } = ctx
  if ((active === 'dodge' || active === 'burn' || active === 'sponge' || active === 'blur' || active === 'sharpen' || active === 'smudge' || active === 'mixer') && (d.maskTarget || d.channelTarget)) {
    notify('refusal', 'This tool paints layer pixels only.')
    return false
  }
  if (active === 'cloneStamp' || active === 'healing') {
    if (e.altKey) {
      store.set({ cloneSource: { x: Math.round(start.x), y: Math.round(start.y) }, cloneOffset: null, status: 'Clone source set.', docStatus: 'Clone source set.' })
      return false
    }
    if (!store.state.cloneSource) {
      notify('refusal', 'Could not use the clone stamp because the area to clone has not been defined (Option-click to define a source point).')
      return false
    }
    if (d.maskTarget || d.channelTarget) {
      notify('refusal', 'The clone stamp paints layer pixels only.')
      return false
    }
  }
  if ((active === 'spotHealing' || active === 'historyBrush' || active === 'colorReplace' || active === 'patternStamp') && (d.maskTarget || d.channelTarget)) {
    const names = { historyBrush: 'history brush', colorReplace: 'color replacement tool', patternStamp: 'pattern stamp tool' } as const
    const name = active in names ? names[active as keyof typeof names] : 'spot healing brush'
    notify('refusal', `The ${name} paints layer pixels only.`)
    return false
  }
  const painting = isBrushTool(active) || toning
  const movesGroup = active === 'move' && !d.selection
  const refuse: LockName[] = active === 'brush' || active === 'pencil' || active === 'colorReplace' || active === 'patternStamp' ? ['pixels'] : active === 'eraser' ? ['pixels'] : active === 'move' ? (d.selection ? ['pixels', 'position', 'transparent'] : ['position']) : []
  const locks = { verb: `use the ${active} tool`, refuse }
  if (!actions.guardLayer(d, { hidden: 'use the tool', locks, ...(movesGroup ? {} : { group: 'use the tool' }), ...(painting ? { text: 'painting on it' } : {}) })) return false
  return true
}

export function stroke(ctx: GestureContext, requested: PaintTool, layerId: string, toning: boolean): Gesture {
  const { e, d, canvas, start, meter } = ctx
  const toHistory = requested === 'eraser' && !d.maskTarget && !d.channelTarget && (store.state.eraseToHistory || e.altKey)
  const mixer = requested === 'mixer' ? store.state.mixer : null
  const active: Exclude<PaintTool, 'mixer'> = toHistory ? 'historyBrush' : requested === 'mixer' ? 'smudge' : requested
  const toneSettings = store.state.tone
  const eraser = store.state.eraserMode === 'pencil' ? { ...store.state.eraser, hardness: 1 } : store.state.eraser
  const base = requested === 'eraser' ? eraser : active === 'pencil' ? { ...store.state.brush, hardness: 1 } : store.state.brush
  const strength = active === 'sponge' ? toneSettings.spongeFlow : active === 'smudge' && mixer ? 1 - mixer.wet * mixer.mix : active === 'blur' || active === 'sharpen' || active === 'smudge' ? store.state.focus[active] : toneSettings.exposure
  const smudgeSpacing = active === 'smudge' ? Math.max(1, base.size * 0.05) : 0
  const rate = active === 'smudge' ? strength ** (smudgeSpacing / (base.size * 0.25)) : strength
  const settings = toning ? { ...base, opacity: rate, flow: mixer ? mixer.flow : 1 } : base
  const onMask = d.maskTarget || !!d.channelTarget
  const ink = d.filterMaskTarget ? unseenInk(d.snapshot.width, d.snapshot.height) : d.display
  const jitter = base.colorDynamics && !onMask && !toning && active !== 'eraser' && active !== 'historyBrush' && active !== 'cloneStamp' && active !== 'healing' && active !== 'spotHealing'
  const paintsBg = active === 'eraser' && !onMask && (actions.backgroundFill(d, layerId) !== null || effectiveLocks(d.layers, layerId).transparent)
  const picked = (onMask && active === 'eraser') || paintsBg ? store.state.bg : jitter ? jitterColor(store.state.fg, store.state.bg, base) : store.state.fg
  const inMode = (c: readonly [number, number, number]): readonly [number, number, number] =>
    d.snapshot.color_mode === 'bitmap' && !onMask
      ? bitOf(c)
      : (d.snapshot.color_mode === 'gray' || d.snapshot.color_mode === 'duotone') && !onMask
        ? grayOf(c) : d.snapshot.color_mode === 'indexed' && !onMask && d.snapshot.palette?.length ? nearestPaletteColor(c, d.snapshot.palette) : c
  let fg = inMode(picked)
  let cloneOffset: readonly [number, number] | undefined
  let cloneTransform: CloneMatrix | undefined
  const history = active === 'historyBrush' ? d.historySourceId(layerId) : null
  if (history) cloneOffset = [0, 0]
  if (active === 'cloneStamp' || active === 'healing') {
    const src = store.state.cloneSource!
    cloneOffset = store.state.cloneAligned && store.state.cloneOffset ? store.state.cloneOffset : [Math.round(start.x - src.x), Math.round(start.y - src.y)]
    if (store.state.cloneAligned) store.set({ cloneOffset })
    cloneTransform = cloneMatrix(src, cloneOffset, store.state.cloneXf)
  }
  const tool = active === 'patternStamp' ? ('pattern' as const) : active === 'colorReplace' ? ('color_replace' as const) : active === 'cloneStamp' ? ('clone' as const) : active === 'historyBrush' ? ('history' as const) : active === 'healing' ? ('heal' as const) : active === 'spotHealing' ? ('spot_heal' as const) : paintsBg ? ('brush' as const) : active
  const styleTool = tool === 'sponge' ? toneSettings.sponge : tool === 'heal' || tool === 'history' ? ('clone' as const) : tool === 'spot_heal' || tool === 'pencil' || tool === 'color_replace' || tool === 'pattern' ? ('brush' as const) : tool
  const toneRange = active === 'dodge' || active === 'burn' ? { toneRange: ['shadows', 'midtones', 'highlights'].indexOf(toneSettings.range) } : {}
  const spot = tool === 'spot_heal'
  const finger = active === 'smudge' && (mixer ? mixer.loadEach : store.state.focus.finger)
  const sampleAll = (active === 'blur' || active === 'sharpen' || active === 'smudge') && (mixer ? mixer.sampleAll : store.state.focus.sampleAll)
  const tipTools = active !== 'smudge' && active !== 'healing' && active !== 'spotHealing' && active !== 'colorReplace' && active !== 'patternStamp'
  const sampled = tipTools ? tipOf(base.tip) : undefined
  const texture = tipTools ? brushTexture(store.state.patterns, base) : undefined
  const tip = active === 'smudge' || (base.roundness >= 1 && !sampled) ? {} : { angle: base.angle, roundness: base.roundness }
  const dualOn = tipTools && base.dualBrush
  const perTip = jitter && base.colorPerTip && (active === 'brush' || active === 'pencil')
  const modeTool = (active === 'brush' || active === 'pencil') && !onMask && base.paintMode !== 'normal'
  const paintMode = modeTool ? (base.paintMode === 'behind' ? 100 : base.paintMode === 'clear' ? 101 : BLEND_INDEX[base.paintMode]) : 0
  const tipColors: number[] = []
  const dualTip = dualOn && base.dualTip ? tipOf(base.dualTip) : undefined
  const dualStyle = dualOn
    ? { dual: { size: base.dualSize, hardness: 1, mode: dualModeIndex(base.dualMode), ...(dualTip ? { tip: { w: dualTip.w, h: dualTip.h, data: dualTip.data } } : {}) } }
    : {}
  const style = { tool: styleTool, color: spot ? ([0, 0, 0] as const) : fg, size: settings.size, hardness: settings.hardness, ...tip, opacity: spot ? 0.5 : tool === 'color_replace' || tool === 'pattern' ? 0.35 * settings.opacity : settings.opacity, flow: settings.flow, clip: null, target: onMask ? 'mask' : 'pixels', lockAlpha: !onMask && effectiveLocks(d.layers, layerId).transparent, ...(sampled ? { tip: { w: sampled.w, h: sampled.h, data: sampled.data } } : {}), ...(texture ? { texture } : {}), ...(tipTools && base.noise ? { noise: true } : {}), ...(tipTools && !onMask && base.wetEdges ? { wet: true } : {}), ...(cloneOffset ? { cloneOffset } : {}), ...(cloneTransform ? { cloneTransform } : {}), ...toneRange, ...(finger ? { finger } : {}), ...(history ? { cloneId: history.id } : {}), ...dualStyle, ...(perTip ? { tipColors: true } : {}), ...(mixer ? { mixerLoad: mixer.load } : {}), ...(paintMode ? { paintMode } : {}), ...(active === 'sharpen' && store.state.focus.protect ? { protectDetail: true } : {}), ...(sampleAll ? { sampleAll: true } : {}) } as const
  const shaper = active !== 'smudge' && hasDynamics(base) ? new DabShaper(base, Math.random, settings.size) : null
  const sizeAt = shaper && !base.scattering ? shaper.sizeScale.bind(shaper) : null
  const path = active === 'smudge' ? new DabPath(settings.size, 0.05) : new DabPath(settings.size * ('roundness' in tip ? base.roundness : 1), base.spacing, sizeAt)
  const scatter = active !== 'smudge' && base.scattering && (base.scatter > 0 || base.count > 1) ? new ScatterDabs(settings.size, base) : null
  const symmetry = store.state.symmetry
  const symmetric = symmetry.mode !== 'off' && SYMMETRY_TOOLS.includes(active)
  const mirror = symmetric ? new SymmetryDabs(symmetry, d.snapshot.width, d.snapshot.height, 'angle' in tip ? base.angle : 0, 'angle' in tip) : null
  const dualPath = dualOn ? new DabPath(base.dualSize, base.dualSpacing) : null
  const dualScatter =
    dualOn && (base.dualScatter > 0 || base.dualCount > 1)
      ? new ScatterDabs(base.dualSize, { scatter: base.dualScatter, bothAxes: base.dualBothAxes, count: base.dualCount, countJitter: 0 })
      : null
  const dualMirror = dualOn && symmetric ? new SymmetryDabs(symmetry, d.snapshot.width, d.snapshot.height, 0, false) : null
  const dualAll: number[] = []
  const dualEmit = (added: number[] | undefined) => {
    if (!dualPath || !added || added.length === 0) return
    const placed = dualScatter ? dualScatter.apply(added, dualPath.recent) : added
    const out = dualMirror ? dualMirror.apply(placed).dabs : placed
    dualAll.push(...out)
    ink.addDualDabs(out)
  }
  if (e.pointerType === 'pen' && !store.state.penSeen) store.set({ penSeen: true })
  ink.beginStroke(style)
  const sx = Math.floor(start.x)
  const sy = Math.floor(start.y)
  const autoErase =
    active === 'pencil' && store.state.pencilAutoErase && !onMask && sx >= 0 && sy >= 0 && sx < d.snapshot.width && sy < d.snapshot.height
      ? d.display
          .readPixels({ layer: layerId }, { x: sx, y: sy, w: 1, h: 1 })
          .then((px) => {
            if (!(px[3]! > 0 && px[0] === fg[0] && px[1] === fg[1] && px[2] === fg[2])) return
            fg = inMode(store.state.bg)
            ink.recolorStroke(fg)
            viewport.invalidate()
          })
          .catch(() => undefined)
      : null
  const t0 = performance.now()
  meter.current.flush('idle')
  const smooth = active === 'smudge' ? 0 : base.smoothing
  const zoom = Math.max(0.01, d.view.zoom)
  const rope = smooth > 0 && base.smoothPulled ? (smooth * 90) / (base.smoothZoom ? zoom : 1) : 0
  const weight = smooth > 0 && !base.smoothPulled ? Math.min(0.95, base.smoothZoom ? smooth / Math.max(1, zoom) : smooth) : 0
  const follow = 1 - 0.92 * weight
  let held: { x: number; y: number } | null = null
  let lastMove = performance.now()
  let lastPen = posed(penOf(e), isPenEvent(e), base)
  let lastRaw = toDoc(d, canvas, e)
  const builds =
    base.airbrush &&
    (active === 'brush' || active === 'cloneStamp' || active === 'patternStamp' || active === 'historyBrush' || active === 'dodge' || active === 'burn' || active === 'sponge' || (active === 'eraser' && store.state.eraserMode === 'brush'))
  let lastDab = performance.now()
  const place = (x: number, y: number, pen: ReturnType<typeof penOf>) => {
    emit(path.add(x, y, pen))
    dualEmit(dualPath?.add(x, y, pen))
  }
  const emit = (added: number[]) => {
    if (added.length) lastDab = performance.now()
    const placed = scatter ? scatter.apply(added, path.recent) : added
    const shapes = shaper ? shaper.apply(placed, scatter ? scatter.recent : path.recent) : undefined
    const repeat = mirror ? mirror.copies.length : 1
    const colors: number[] = []
    if (perTip) {
      for (let i = 0; i + 1 < placed.length; i += 2) {
        const c = inMode(jitterColor(store.state.fg, store.state.bg, base))
        for (let k = 0; k < repeat; k++) colors.push(c[0], c[1], c[2])
      }
      tipColors.push(...colors)
    }
    const unit = perTip ? colors.map((v) => v / 255) : undefined
    if (!mirror) {
      ink.addDabs(placed, shapes, unit)
      return
    }
    const copies = mirror.apply(placed, shapes)
    ink.addDabs(copies.dabs, copies.shapes, unit)
  }
  const feed = (samples: readonly PointerEvent[]) => {
    for (const s of samples) {
      const raw = toDoc(d, canvas, s)
      const pen = posed(penOf(s), isPenEvent(s), base)
      lastPen = pen
      lastRaw = raw
      lastMove = performance.now()
      if (weight > 0) {
        held = held ? { x: held.x + (raw.x - held.x) * follow, y: held.y + (raw.y - held.y) * follow } : { x: raw.x, y: raw.y }
        place(held.x, held.y, pen)
        continue
      }
      if (rope > 0) {
        held ??= { x: raw.x, y: raw.y }
        const dx = raw.x - held.x
        const dy = raw.y - held.y
        const dist = Math.hypot(dx, dy)
        if (dist > rope) held = { x: held.x + (dx * (dist - rope)) / dist, y: held.y + (dy * (dist - rope)) / dist }
        else if (path.last) continue
        place(held.x, held.y, pen)
        continue
      }
      place(raw.x, raw.y, pen)
    }
    viewport.invalidate()
  }
  feed([e])
  const airbrush = builds
    ? setInterval(() => {
        if (performance.now() - lastDab < AIRBRUSH_MS) return
        emit(path.hold(lastPen))
        dualEmit(dualPath?.hold(lastPen))
        viewport.invalidate()
      }, AIRBRUSH_MS)
    : null
  const catchUp =
    (rope > 0 || weight > 0) && base.smoothCatchUp
      ? setInterval(() => {
          if (!held || performance.now() - lastMove < CATCH_UP_IDLE_MS) return
          const dx = lastRaw.x - held.x
          const dy = lastRaw.y - held.y
          if (Math.hypot(dx, dy) < 0.5) return
          const k = weight > 0 ? follow : 0.25
          held = { x: held.x + dx * k, y: held.y + dy * k }
          place(held.x, held.y, lastPen)
          viewport.invalidate()
        }, CATCH_UP_MS)
      : null
  let lastSample: { x: number; y: number; t: number } | null = { x: e.clientX, y: e.clientY, t: e.timeStamp }
  return {
    move: (ev) => {
      const samples = samplesOf(ev)
      meter.current.record(samples)
      let previous = lastSample
      for (const s of samples) {
        if (previous && Math.hypot(s.clientX - previous.x, s.clientY - previous.y) > 150) {
          console.log(
            `[input-jump] ${JSON.stringify({ from: previous, to: { x: s.clientX, y: s.clientY, t: s.timeStamp }, event: { x: ev.clientX, y: ev.clientY, t: ev.timeStamp }, samples: samples.length, downAt: { x: e.clientX, y: e.clientY, t: e.timeStamp } })}`,
          )
        }
        previous = { x: s.clientX, y: s.clientY, t: s.timeStamp }
      }
      lastSample = previous
      feed(samples)
    },
    up: async () => {
      if (airbrush) clearInterval(airbrush)
      if (catchUp) clearInterval(catchUp)
      await autoErase
      if ((rope > 0 || weight > 0) && base.smoothCatchUpEnd && held && Math.hypot(lastRaw.x - held.x, lastRaw.y - held.y) > 0.5) {
        place(lastRaw.x, lastRaw.y, lastPen)
        viewport.invalidate()
      }
      const rect = await ink.endStroke()
      meter.current.flush(active === 'eraser' ? 'eraser' : 'brush')
      viewport.invalidate()
      const dabs = mirror ? mirror.dabs : scatter ? scatter.all : path.all
      perf.span('stroke', 'gpu', performance.now() - t0, { dabs: dabs.length / 2 })
      if (!rect) return
      const { size, hardness, opacity, flow, clip } = style
      const source = history ? (history.snapshot !== null ? { source_snapshot: history.snapshot } : { source_step: history.step }) : cloneOffset ? { source: { dx: cloneOffset[0], dy: cloneOffset[1], ...(cloneTransform ? { transform: cloneTransform } : {}) } } : {}
      const cr = store.state.colorReplace
      const replaceArgs =
        tool === 'color_replace'
          ? {
              mode: cr.mode,
              sampling: cr.sampling,
              limits: cr.limits,
              tolerance: cr.tolerance,
              ...(cr.sampling === 'swatch' ? { sample: store.state.bg } : {}),
            }
          : {}
      const toneArgs = active === 'sponge' ? { mode: toneSettings.sponge } : active === 'dodge' || active === 'burn' ? { range: toneSettings.range } : replaceArgs
      const shapes = mirror ? (mirror.shapes.length ? wireShapes(mirror.shapes) : {}) : shaper ? shaper.wire() : {}
      const opacityArg = spot || tool === 'color_replace' || tool === 'pattern' ? settings.opacity : opacity
      if (tool === 'pattern') {
        actions.commitPatternStroke(d, layerId, { color: fg, size, hardness, ...tip, opacity: opacityArg, flow, clip, dabs, ...shapes })
        return
      }
      const stroke = { tool, color: fg, size, hardness, ...tip, opacity: opacityArg, flow, clip, dabs, ...shapes, ...source, ...toneArgs, ...(perTip ? { dab_colors: tipColors } : {}), ...(mixer ? { load: mixer.load } : {}), ...(modeTool ? { blend: base.paintMode } : {}), ...(active === 'sharpen' && store.state.focus.protect ? { protect_detail: true } : {}), ...(sampleAll ? { sample_all: true } : {}), ...(spot ? { type: store.state.spot.type, ...(store.state.spot.sampleAll ? { sample_all: true } : {}) } : {}) }
      const tipBytes = sampled?.data.length ?? 0
      const tipArg = sampled ? { tip: { w: sampled.w, h: sampled.h, binary_index: 0, offset: 0 } } : {}
      const texArg = texture
        ? { texture: { w: texture.w, h: texture.h, binary_index: 0, offset: tipBytes, scale: texture.scale, depth: texture.depth, mode: texture.subtract ? ('subtract' as const) : ('multiply' as const), ...(texture.eachTip ? {} : { each_tip: false }) } }
        : {}
      const dualArg =
        dualOn && dualAll.length
          ? {
              dual: {
                size: base.dualSize,
                hardness: 1,
                mode: base.dualMode,
                dabs: dualAll,
                ...(dualTip ? { tip: { w: dualTip.w, h: dualTip.h, binary_index: 0, offset: tipBytes + (texture?.data.length ?? 0) } } : {}),
              },
            }
          : {}
      const bin = sampled || texture || dualTip ? concatBytes([sampled?.data, texture?.data, dualTip?.data]) : undefined
      const extras = { ...(tipTools && base.noise ? { noise: true } : {}), ...(tipTools && !onMask && base.wetEdges ? { wet_edges: true } : {}) }
      actions.commitStroke(d, layerId, { ...stroke, ...tipArg, ...texArg, ...extras, ...dualArg, ...(finger ? { finger } : {}) }, onMask, bin, toHistory ? 'Eraser' : mixer ? 'Mixer Brush Tool' : undefined)
    },
  }
}

const AIRBRUSH_MS = 40
const CATCH_UP_MS = 16
const CATCH_UP_IDLE_MS = 30
