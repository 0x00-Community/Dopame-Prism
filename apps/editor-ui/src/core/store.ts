import { useSyncExternalStore } from 'react'
import type { GpuEngine } from '../gpu/engine.ts'
import type { DocumentSession } from './session.ts'
import type { TransformParts } from '../tools/affine.ts'
import type { Quad, QuadMode } from '../tools/projective.ts'
import { BUILT_IN_PATTERNS, type Pattern } from './patterns.ts'
import type { TextAlign, TextSpec, TextStyle } from '../tools/text.ts'
import type { CompatReport, JournalEntry, MacroSelection, MacroSet, Rgb, Subpath } from './types.ts'
import type { GradientKind, GradientPreset } from './gradient.ts'

export type ToolId = 'move' | 'marquee' | 'ellipse' | 'lasso' | 'polygon' | 'quickSelection' | 'wand' | 'crop' | 'pen' | 'addAnchor' | 'deleteAnchor' | 'convertPoint' | 'type' | 'pathSelect' | 'directSelect' | 'rectangle' | 'roundedRect' | 'ellipseShape' | 'eyedropper' | 'colorSampler' | 'ruler' | 'brush' | 'spotHealing' | 'healing' | 'cloneStamp' | 'historyBrush' | 'dodge' | 'burn' | 'sponge' | 'blur' | 'sharpen' | 'smudge' | 'eraser' | 'backgroundEraser' | 'magicEraser' | 'bucket' | 'gradient' | 'hand' | 'zoom'

export type SelectionMode = 'replace' | 'add' | 'subtract' | 'intersect'

export interface SelectSettings {
  mode: SelectionMode
  feather: number
  antialias: boolean
}

export interface WandSettings {
  tolerance: number
  contiguous: boolean
  allLayers: boolean
}

export type SelectionDraft =
  | { readonly kind: 'rect' | 'ellipse'; readonly x: number; readonly y: number; readonly w: number; readonly h: number }
  | { readonly kind: 'lasso' | 'polygon'; readonly points: readonly number[]; readonly cursor: readonly [number, number] | null; readonly mode: SelectionMode }
  | { readonly kind: 'move'; readonly dx: number; readonly dy: number }
  | { readonly kind: 'shape'; readonly shape: import('./types.ts').ShapeKind; readonly x: number; readonly y: number; readonly w: number; readonly h: number; readonly radius: number; readonly fill: Rgb }

export interface BrushSettings {
  size: number
  hardness: number
  opacity: number
  flow: number
  // Brush tip: Angle (degrees), Roundness (0..1], Spacing (fraction of the size)
  angle: number
  roundness: number
  spacing: number
}

export interface BucketSettings {
  tolerance: number
  contiguous: boolean
  allLayers: boolean
  opacity: number
}

export interface GradientSettings {
  kind: GradientKind
  preset: GradientPreset
  opacity: number
  reverse: boolean
}

export interface AppState {
  readonly engine: GpuEngine | null
  readonly cpu: boolean
  readonly gpuError: string | null
  readonly backend: { runtime: string; worker: string } | null
  readonly docs: readonly DocumentSession[]
  readonly activeDoc: string | null
  readonly tool: ToolId
  readonly fg: Rgb
  readonly bg: Rgb
  readonly brush: BrushSettings
  readonly eraser: BrushSettings
  // Dodge / Burn (range, exposure) and Sponge (mode, flow); they use the brush's size and hardness.
  readonly tone: { readonly range: 'shadows' | 'midtones' | 'highlights'; readonly exposure: number; readonly sponge: 'saturate' | 'desaturate'; readonly spongeFlow: number }
  // Blur / Sharpen / Smudge Strength, kept per tool as Photoshop does; Smudge's Finger Painting
  readonly focus: { readonly blur: number; readonly sharpen: number; readonly smudge: number; readonly finger: boolean }
  readonly bucket: BucketSettings
  // Background Eraser: Sampling, Limits, Tolerance (0..255), Protect Foreground Color
  readonly bgEraser: { readonly sampling: 'continuous' | 'once'; readonly limits: 'contiguous' | 'discontiguous'; readonly tolerance: number; readonly protect: boolean }
  // Magic Eraser: the bucket's settings plus Anti-alias
  readonly magicEraser: BucketSettings & { readonly antialias: boolean }
  readonly shapeRadius: number
  readonly gradient: GradientSettings
  readonly select: SelectSettings
  readonly wand: WandSettings
  readonly draft: SelectionDraft | null
  // Paths panel selection (shown on the canvas) and the Pen tool's open subpath
  readonly activePath: string | null
  readonly penSubpath: number | null
  readonly modifyKind: 'expand' | 'contract' | 'border' | 'smooth'
  // Select > Color Range: colours sampled by clicking the image while the dialog is open
  readonly colorSamples: ReadonlyArray<readonly [number, number, number]>
  // The anchor being placed while its handle is dragged (document pixels)
  readonly penDrag: { readonly x: number; readonly y: number; readonly hx: number; readonly hy: number } | null
  // Path editing: the active path's subpaths while a drag edits them, and the anchor
  // the Direct Selection tool has selected
  readonly pathPreview: readonly Subpath[] | null
  readonly pathAnchor: { readonly subpath: number; readonly index: number } | null
  readonly flyout: string | null
  readonly groupTool: Readonly<Record<string, ToolId>>
  // Clone Stamp: the Option-clicked source point, and (Aligned) the offset from the
  // painted point back to the source, fixed by the first stroke after the click.
  readonly cloneSource: { readonly x: number; readonly y: number } | null
  readonly cloneOffset: readonly [number, number] | null
  readonly cloneAligned: boolean
  readonly dialog:
    | 'new'
    | 'about'
    | 'imageSize'
    | 'canvasSize'
    | 'feather'
    | 'saveSelection'
    | 'colorRange'
    | 'modifySelection'
    | 'strokeSelection'
    | 'loadSelection'
    | 'levels'
    | 'hueSaturation'
    | 'threshold'
    | 'curves'
    | 'brightnessContrast'
    | 'posterize'
    | 'exposure'
    | 'vibrance'
    | 'colorBalance'
    | 'blackWhite'
    | 'gradientMap'
    | 'photoFilter'
    | 'fade'
    | 'newAction'
    | 'channelMixer'
    | 'selectiveColor'
    | 'replaceColor'
    | 'mosaic'
    | 'crystallize'
    | 'median'
    | 'wind'
    | 'offset'
    | 'dustScratches'
    | 'traceContour'
    | 'tiles'
    | 'custom'
    | 'fibers'
    | 'hsbHsl'
    | 'pointillize'
    | 'wave'
    | 'zigzag'
    | 'gaussianBlur'
    | 'unsharpMask'
    | 'addNoise'
    | 'newGuide'
    | 'fill'
    | 'trim'
    | 'boxBlur'
    | 'motionBlur'
    | 'highPass'
    | 'minimum'
    | 'maximum'
    | 'emboss'
    | 'twirl'
    | 'pinch'
    | 'spherize'
    | 'polar'
    | 'ripple'
    | 'compat'
    | 'recover'
    | 'layerStyle'
    | null
  readonly stylePage: import('./styles.ts').StylePage
  readonly menu: string | null
  readonly status: string
  readonly hud: boolean
  readonly rulers: boolean
  // Guides: per document id; the one being dragged (`index` set when an existing one moves).
  readonly guides: Readonly<Record<string, import('./guides.ts').Guides>>
  readonly showGuides: boolean
  readonly snap: boolean
  // View > Show > Grid and View > Snap To > Grid: gridlines every gridSpacing document
  // pixels with gridSubdivisions subdivisions (Photoshop's Preferences > Guides, Grid)
  // Edit > Define Pattern adds to these (page-side presets, as in Photoshop)
  readonly patterns: readonly Pattern[]
  readonly showGrid: boolean
  readonly snapGrid: boolean
  readonly gridSpacing: number
  readonly gridSubdivisions: number
  readonly lockGuides: boolean
  // Color Sampler tool: up to four sample points (document pixels), shown in Info
  readonly samplers: ReadonlyArray<{ readonly x: number; readonly y: number }>
  // Ruler tool: the measuring line, in document pixels
  readonly ruler: { readonly x0: number; readonly y0: number; readonly x1: number; readonly y1: number } | null
  readonly guideDrag: { readonly axis: 'h' | 'v'; readonly pos: number; readonly index?: number } | null
  // `selection`: Free Transform of the selected pixels only (protocol §5.5);
  // `outline`: Select > Transform Selection (the selection only, no pixels).
  // Free Transform; `quad` once a corner or side was dragged as a free quadrilateral
  // (Skew / Distort / Perspective, `mode` from Edit > Transform or ⌘-drag)
  readonly transform: (TransformParts & { readonly layerId: string; readonly selection?: boolean; readonly outline?: boolean; readonly quad?: Quad; readonly mode?: QuadMode }) | null
  readonly typeSettings: { readonly family: string; readonly style: TextStyle; readonly size: number; readonly align: TextAlign }
  readonly textEdit: { readonly layerId: string | null; readonly spec: TextSpec } | null
  readonly crop: { readonly x: number; readonly y: number; readonly w: number; readonly h: number } | null
  readonly compat: { readonly file: string; readonly action: 'open' | 'save'; readonly report: CompatReport } | null
  readonly journals: readonly JournalEntry[]
  readonly panels: { readonly color: boolean; readonly properties: boolean; readonly layers: boolean; readonly history: boolean; readonly navigator: boolean; readonly info: boolean; readonly histogram: boolean }
  readonly tabs: Readonly<Record<string, number>>
  // Actions panel: the sets, what is selected, the action being recorded or played.
  readonly macros: readonly MacroSet[]
  readonly macroSelection: MacroSelection | null
  readonly macroRecording: string | null
  readonly macroPlaying: string | null
}

type Listener = () => void

class Store {
  #state: AppState = {
    engine: null,
    cpu: false,
    gpuError: null,
    backend: null,
    docs: [],
    activeDoc: null,
    tool: 'brush',
    fg: [0, 0, 0],
    bg: [255, 255, 255],
    brush: { size: 30, hardness: 0.8, opacity: 1, flow: 1, angle: 0, roundness: 1, spacing: 0.25 },
    eraser: { size: 50, hardness: 0.5, opacity: 1, flow: 1, angle: 0, roundness: 1, spacing: 0.25 },
    tone: { range: 'midtones', exposure: 0.5, sponge: 'desaturate', spongeFlow: 0.5 },
    focus: { blur: 0.5, sharpen: 0.5, smudge: 0.5, finger: false },
    bucket: { tolerance: 32, contiguous: true, allLayers: false, opacity: 1 },
    bgEraser: { sampling: 'continuous', limits: 'contiguous', tolerance: 128, protect: false },
    magicEraser: { tolerance: 32, contiguous: true, allLayers: false, opacity: 1, antialias: true },
    shapeRadius: 10,
    gradient: { kind: 'linear', preset: 'fg-bg', opacity: 1, reverse: false },
    select: { mode: 'replace', feather: 0, antialias: true },
    wand: { tolerance: 32, contiguous: true, allLayers: false },
    draft: null,
    activePath: null,
    penSubpath: null,
    modifyKind: 'expand',
    colorSamples: [],
    penDrag: null,
    pathPreview: null,
    pathAnchor: null,
    flyout: null,
    groupTool: {},
    cloneSource: null,
    cloneOffset: null,
    cloneAligned: true,
    dialog: null,
    stylePage: 'blending',
    menu: null,
    status: 'Starting…',
    hud: false,
    rulers: true,
    guides: {},
    showGuides: true,
    snap: true,
    patterns: BUILT_IN_PATTERNS,
    showGrid: false,
    snapGrid: true,
    gridSpacing: 100,
    gridSubdivisions: 4,
    lockGuides: false,
    guideDrag: null,
    ruler: null,
    samplers: [],
    transform: null,
    crop: null,
    compat: null,
    journals: [],
    typeSettings: { family: 'Helvetica', style: 'Regular', size: 72, align: 'left' },
    textEdit: null,
    panels: { color: true, properties: true, layers: true, history: true, navigator: false, info: false, histogram: false },
    tabs: {},
    macros: [],
    macroSelection: null,
    macroRecording: null,
    macroPlaying: null,
  }
  readonly #listeners = new Set<Listener>()

  get state(): AppState {
    return this.#state
  }

  set(patch: Partial<AppState> | ((state: AppState) => Partial<AppState>)): void {
    const next = typeof patch === 'function' ? patch(this.#state) : patch
    this.#state = { ...this.#state, ...next }
    for (const listener of this.#listeners) listener()
  }

  subscribe = (listener: Listener): (() => void) => {
    this.#listeners.add(listener)
    return () => this.#listeners.delete(listener)
  }

  get doc(): DocumentSession | null {
    const id = this.#state.activeDoc
    return this.#state.docs.find((d) => d.id === id) ?? null
  }
}

export const store = new Store()

export function useApp<T>(select: (state: AppState) => T): T {
  return useSyncExternalStore(store.subscribe, () => select(store.state))
}

export function useDoc(): DocumentSession | null {
  const docs = useApp((s) => s.docs)
  const active = useApp((s) => s.activeDoc)
  const doc = docs.find((d) => d.id === active) ?? null
  useSyncExternalStore(
    (listener) => (doc ? doc.subscribe(listener) : () => undefined),
    () => doc?.version ?? -1,
  )
  return doc
}

export function rgbToHex(c: Rgb): string {
  return '#' + c.map((v) => v.toString(16).padStart(2, '0')).join('')
}

export function rgbToHsv([r, g, b]: Rgb): [number, number, number] {
  const rf = r / 255
  const gf = g / 255
  const bf = b / 255
  const max = Math.max(rf, gf, bf)
  const min = Math.min(rf, gf, bf)
  const d = max - min
  let h = 0
  if (d > 0) {
    if (max === rf) h = ((gf - bf) / d) % 6
    else if (max === gf) h = (bf - rf) / d + 2
    else h = (rf - gf) / d + 4
    h *= 60
    if (h < 0) h += 360
  }
  return [h, max === 0 ? 0 : d / max, max]
}

export function hsvToRgb(h: number, s: number, v: number): Rgb {
  const c = v * s
  const x = c * (1 - Math.abs(((h / 60) % 2) - 1))
  const m = v - c
  const [r, g, b] = h < 60 ? [c, x, 0] : h < 120 ? [x, c, 0] : h < 180 ? [0, c, x] : h < 240 ? [0, x, c] : h < 300 ? [x, 0, c] : [c, 0, x]
  return [Math.round((r + m) * 255), Math.round((g + m) * 255), Math.round((b + m) * 255)]
}
