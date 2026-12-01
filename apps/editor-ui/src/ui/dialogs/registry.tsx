import type { ComponentType } from 'react'
import type { AppState } from '../../state/store.ts'
import { AboutDialog, NewDocumentDialog } from '../app/chrome.tsx'
import { LayerStyleDialog } from './layerStyle.tsx'
import { MaskRemoveDialog } from './maskRemove.tsx'
import { NewActionDialog } from '../panels/actions.tsx'
import { AssignProfileDialog, ConvertProfileDialog, ProfileMismatchDialog } from './profiles.tsx'
import { ProofSetupDialog } from './proofSetup.tsx'
import { SelectAndMaskDialog } from './selection.tsx'
import { LiquifyDialog } from './liquify.tsx'
import { GradientEditorDialog } from './gradientEditor.tsx'
import { ApplyImageDialog } from './applyImage.tsx'
import { CalculationsDialog } from './calculations.tsx'
import { SaveChangesDialog } from './saveChanges.tsx'
import { AutoAlignDialog, AutoBlendDialog } from './autoAlign.tsx'
import { ScaleEffectsDialog } from './scaleEffects.tsx'
import { GlobalLightDialog } from './globalLight.tsx'
import { MeasureScaleDialog } from './measureScale.tsx'
import { PurgeDialog } from './purge.tsx'
import { StatisticsDialog } from './statistics.tsx'
import { ColorTableDialog, IndexedColorDialog } from './indexedColor.tsx'
import { BitmapDialog } from './bitmap.tsx'
import { FitImageDialog } from './fitImage.tsx'
import { ExportAsDialog } from './exportAs.tsx'
import { SaveCopyDialog } from './saveCopy.tsx'
import { ColorSettingsDialog } from './colorSettings.tsx'
import { SearchDialog } from './search.tsx'
import { FileInfoDialog } from './fileInfo.tsx'
import { ExportLayersDialog } from './exportLayers.tsx'
import { ExportArtboardsDialog, NewArtboardDialog } from './artboards.tsx'
import { ImageProcessorDialog } from './imageProcessor.tsx'
import { CompsToFilesDialog } from './compsToFiles.tsx'
import { BatchDialog } from './batch.tsx'
import { ContactSheetDialog } from './contactSheet.tsx'
import { LoadStackDialog } from './loadStack.tsx'
import { SaveForWebDialog } from './saveForWeb.tsx'
import { PhotomergeDialog } from './photomerge.tsx'
import { MergeHdrDialog } from './mergeHdr.tsx'
import { VariablesDialog } from './variables.tsx'
import { ConditionalModeDialog } from './conditionalMode.tsx'
import { NewToolPresetDialog } from '../panels/toolPresets.tsx'
import { DuotoneDialog } from './duotone.tsx'
import { DeleteWorkspaceDialog, NewWorkspaceDialog } from './workspaces.tsx'
import { ChannelOptionsDialog } from './channelOptions.tsx'
import { DefringeDialog } from './defringe.tsx'
import { FilterGalleryDialog } from './filters/gallery.tsx'
import { LensBlurDialog, RadialBlurDialog, ShapeBlurDialog, SmartBlurDialog } from './filters/blur.tsx'
import { DisplaceDialog } from './filters/distort.tsx'
import { ExtrudeDialog } from './filters/stylize.tsx'
import { MezzotintDialog } from './filters/pixelate.tsx'
import { MatchColorDialog } from './matchColor.tsx'
import { FocusAreaDialog } from './focusArea.tsx'
import { ColorLookupDialog } from './colorLookup.tsx'
import { EditToolbarDialog } from './toolbar.tsx'
import { StrokePathDialog } from './strokePath.tsx'
import { WarpTextDialog } from './warpText.tsx'
import { GrayscaleDialog } from './grayscale.tsx'
import { DefineBrushDialog, NewBrushPresetDialog } from '../panels/brushes.tsx'
import {
  AddNoiseDialog,
  BlackWhiteDialog,
  BoxBlurDialog,
  BrightnessContrastDialog,
  CanvasSizeDialog,
  ChannelMixerDialog,
  ColorBalanceDialog,
  ColorRangeDialog,
  CompatDialog,
  CrystallizeDialog,
  CurvesDialog,
  CustomFilterDialog,
  DustScratchesDialog,
  EmbossDialog,
  ExposureDialog,
  ExtremeDialog,
  FadeDialog,
  FeatherDialog,
  FibersDialog,
  FillDialog,
  GaussianBlurDialog,
  GradientMapDialog,
  HighPassDialog,
  HsbHslDialog,
  HueSaturationDialog,
  ImageSizeDialog,
  LevelsDialog,
  LoadSelectionDialog,
  MedianDialog,
  SurfaceBlurDialog,
  LensFlareDialog,
  LightingEffectsDialog,
  TreeDialog,
  PictureFrameDialog,
  FlameDialog,
  ShadowsHighlightsDialog,
  CameraRawDialog,
  HdrToningDialog,
  LensCorrectionDialog,
  SmartSharpenDialog,
  DeInterlaceDialog,
  KeyboardShortcutsDialog,
  PreferencesDialog,
  ShearDialog,
  ReduceNoiseDialog,
  ColorHalftoneDialog,
  OilPaintDialog,
  ModifySelectionDialog,
  MosaicDialog,
  MotionBlurDialog,
  NewGuideDialog, NewGuideLayoutDialog, DefineShapeDialog,
  OffsetDialog,
  PhotoFilterDialog,
  PinchDialog,
  PointillizeDialog,
  PolarDialog,
  PosterizeDialog,
  RecoverDialog,
  ReplaceColorDialog,
  RippleDialog,
  SaveSelectionDialog,
  SelectiveColorDialog,
  SpherizeDialog,
  StrokeSelectionDialog,
  ThresholdDialog,
  TilesDialog,
  TraceContourDialog,
  TrimDialog,
  RotateArbitraryDialog,
  TwirlDialog,
  UnsharpMaskDialog,
  VibranceDialog,
  WaveDialog,
  WindDialog,
  ZigZagDialog,
} from './index.tsx'

export type DialogId = NonNullable<AppState['dialog']>

export const DIALOGS: { readonly [K in DialogId]?: ComponentType } = {
  new: NewDocumentDialog,
  about: AboutDialog,
  editToolbar: EditToolbarDialog,
  newBrushPreset: NewBrushPresetDialog,
  defineBrush: DefineBrushDialog,
  strokePath: StrokePathDialog,
  warpText: WarpTextDialog,
  grayscale: GrayscaleDialog,
  imageSize: ImageSizeDialog,
  canvasSize: CanvasSizeDialog,
  feather: FeatherDialog,
  saveSelection: SaveSelectionDialog,
  colorRange: ColorRangeDialog,
  modifySelection: ModifySelectionDialog,
  strokeSelection: StrokeSelectionDialog,
  loadSelection: LoadSelectionDialog,
  levels: LevelsDialog,
  hueSaturation: HueSaturationDialog,
  threshold: ThresholdDialog,
  curves: CurvesDialog,
  brightnessContrast: BrightnessContrastDialog,
  posterize: PosterizeDialog,
  exposure: ExposureDialog,
  vibrance: VibranceDialog,
  colorBalance: ColorBalanceDialog,
  blackWhite: BlackWhiteDialog,
  gradientMap: GradientMapDialog,
  gaussianBlur: GaussianBlurDialog,
  unsharpMask: UnsharpMaskDialog,
  addNoise: AddNoiseDialog,
  newGuide: NewGuideDialog,
  editGuide: NewGuideDialog,
  newGuideLayout: NewGuideLayoutDialog,
  defineShape: DefineShapeDialog,
  fill: FillDialog,
  trim: TrimDialog,
  rotateArbitrary: RotateArbitraryDialog,
  boxBlur: BoxBlurDialog,
  motionBlur: MotionBlurDialog,
  highPass: HighPassDialog,
  photoFilter: PhotoFilterDialog,
  fade: FadeDialog,
  newAction: NewActionDialog,
  channelMixer: ChannelMixerDialog,
  selectiveColor: SelectiveColorDialog,
  replaceColor: ReplaceColorDialog,
  mosaic: MosaicDialog,
  crystallize: CrystallizeDialog,
  median: MedianDialog,
  surfaceBlur: SurfaceBlurDialog,
  lensFlare: LensFlareDialog,
  lightingEffects: LightingEffectsDialog,
  tree: TreeDialog,
  pictureFrame: PictureFrameDialog,
  flame: FlameDialog,
  shadowsHighlights: ShadowsHighlightsDialog,
  cameraRaw: CameraRawDialog,
  gradientEditor: GradientEditorDialog,
  smartSharpen: SmartSharpenDialog,
  deInterlace: DeInterlaceDialog,
  keyboardShortcuts: KeyboardShortcutsDialog,
  preferences: PreferencesDialog,
  shear: ShearDialog,
  displace: DisplaceDialog,
  shapeBlur: ShapeBlurDialog,
  extrude: ExtrudeDialog,
  reduceNoise: ReduceNoiseDialog,
  colorHalftone: ColorHalftoneDialog,
  matchColor: MatchColorDialog,
  applyImage: ApplyImageDialog,
  calculations: CalculationsDialog,
  saveChanges: SaveChangesDialog,
  autoAlign: AutoAlignDialog,
  autoBlend: AutoBlendDialog,
  scaleEffects: ScaleEffectsDialog,
  globalLight: GlobalLightDialog,
  measureScale: MeasureScaleDialog,
  purge: PurgeDialog,
  statistics: StatisticsDialog,
  indexedColor: IndexedColorDialog,
  colorTable: ColorTableDialog,
  duotone: DuotoneDialog,
  bitmap: BitmapDialog,
  newToolPreset: NewToolPresetDialog,
  fitImage: FitImageDialog,
  exportAs: ExportAsDialog,
  saveCopy: SaveCopyDialog,
  colorSettings: ColorSettingsDialog,
  search: SearchDialog,
  fileInfo: FileInfoDialog,
  exportLayers: ExportLayersDialog,
  newArtboard: NewArtboardDialog,
  exportArtboards: ExportArtboardsDialog,
  imageProcessor: ImageProcessorDialog,
  compsToFiles: CompsToFilesDialog,
  batch: BatchDialog,
  contactSheet: ContactSheetDialog,
  loadStack: LoadStackDialog,
  saveForWeb: SaveForWebDialog,
  photomerge: PhotomergeDialog,
  mergeHdr: MergeHdrDialog,
  variables: VariablesDialog,
  conditionalMode: ConditionalModeDialog,
  newWorkspace: NewWorkspaceDialog,
  deleteWorkspace: DeleteWorkspaceDialog,
  channelOptions: ChannelOptionsDialog,
  hdrToning: HdrToningDialog,
  lensCorrection: LensCorrectionDialog,
  radialBlur: RadialBlurDialog,
  lensBlur: LensBlurDialog,
  maskRemove: MaskRemoveDialog,
  focusArea: FocusAreaDialog,
  colorLookup: ColorLookupDialog,
  smartBlur: SmartBlurDialog,
  mezzotint: MezzotintDialog,
  filterGallery: FilterGalleryDialog,
  defringe: DefringeDialog,
  oilPaint: OilPaintDialog,
  wind: WindDialog,
  offset: OffsetDialog,
  dustScratches: DustScratchesDialog,
  traceContour: TraceContourDialog,
  tiles: TilesDialog,
  custom: CustomFilterDialog,
  fibers: FibersDialog,
  hsbHsl: HsbHslDialog,
  pointillize: PointillizeDialog,
  wave: WaveDialog,
  zigzag: ZigZagDialog,
  minimum: () => <ExtremeDialog kind="minimum" />,
  maximum: () => <ExtremeDialog kind="maximum" />,
  emboss: EmbossDialog,
  twirl: TwirlDialog,
  liquify: LiquifyDialog,
  pinch: PinchDialog,
  spherize: SpherizeDialog,
  polar: PolarDialog,
  ripple: RippleDialog,
  compat: CompatDialog,
  profileMismatch: ProfileMismatchDialog,
  assignProfile: AssignProfileDialog,
  convertProfile: ConvertProfileDialog,
  proofSetup: ProofSetupDialog,
  selectAndMask: SelectAndMaskDialog,
  recover: RecoverDialog,
  layerStyle: LayerStyleDialog,
}
