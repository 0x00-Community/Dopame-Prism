import type { ComponentType } from 'react'
import type { DialogId } from '../../state/store.ts'
import { AboutDialog, NewDocumentDialog } from './file/documents.tsx'
import { LayerStyleDialog } from './layer/layerStyle.tsx'
import { MaskRemoveDialog } from './layer/maskRemove.tsx'
import { SmartFilterBlendDialog } from './layer/smartFilterBlend.tsx'
import { RasterizeSmartDialog } from './layer/rasterizeSmart.tsx'
import { NewActionDialog } from './automate/newAction.tsx'
import { AssignProfileDialog, ConvertProfileDialog, ProfileMismatchDialog } from './edit/profiles.tsx'
import { ProofSetupDialog } from './edit/proofSetup.tsx'
import { SelectAndMaskDialog } from './select/selection.tsx'
import { LiquifyDialog } from './filters/liquify.tsx'
import { GradientEditorDialog } from './edit/gradientEditor.tsx'
import { ApplyImageDialog } from './image/applyImage.tsx'
import { CalculationsDialog } from './image/calculations.tsx'
import { SaveChangesDialog } from './file/saveChanges.tsx'
import { SavePrecheckDialog } from './file/savePrecheck.tsx'
import { AutoAlignDialog, AutoBlendDialog } from './edit/autoAlign.tsx'
import { ScaleEffectsDialog } from './layer/scaleEffects.tsx'
import { GlobalLightDialog } from './layer/globalLight.tsx'
import { MeasureScaleDialog } from './image/measureScale.tsx'
import { PurgeDialog } from './edit/purge.tsx'
import { RecoveryFilesDialog } from './edit/recoveryFiles.tsx'
import { StatisticsDialog } from './image/statistics.tsx'
import { ColorTableDialog, IndexedColorDialog } from './image/indexedColor.tsx'
import { BitmapDialog } from './image/bitmap.tsx'
import { FitImageDialog } from './automate/fitImage.tsx'
import { ExportAsDialog } from './export/exportAs.tsx'
import { RawOptionsDialog } from './file/rawOptions.tsx'
import { SaveCopyDialog } from './file/saveCopy.tsx'
import { ColorSettingsDialog } from './prefs/colorSettings.tsx'
import { SearchDialog } from './edit/search.tsx'
import { FileInfoDialog } from './file/fileInfo.tsx'
import { ExportLayersDialog } from './export/exportLayers.tsx'
import { ExportArtboardsDialog, NewArtboardDialog } from './layer/artboards.tsx'
import { ImageProcessorDialog } from './automate/imageProcessor.tsx'
import { CompsToFilesDialog } from './export/compsToFiles.tsx'
import { BatchDialog } from './automate/batch.tsx'
import { ContactSheetDialog } from './automate/contactSheet.tsx'
import { LoadStackDialog } from './automate/loadStack.tsx'
import { SaveForWebDialog } from './export/saveForWeb.tsx'
import { PhotomergeDialog } from './automate/photomerge.tsx'
import { MergeHdrDialog } from './automate/mergeHdr.tsx'
import { VariablesDialog } from './automate/variables.tsx'
import { ConditionalModeDialog } from './automate/conditionalMode.tsx'
import { NewToolPresetDialog } from './edit/toolPreset.tsx'
import { DuotoneDialog } from './image/duotone.tsx'
import { DeleteWorkspaceDialog, NewWorkspaceDialog } from './prefs/workspaces.tsx'
import { ChannelOptionsDialog } from './select/channelOptions.tsx'
import { DefringeDialog } from './layer/defringe.tsx'
import { FilterGalleryDialog } from './filters/gallery.tsx'
import { LensBlurDialog, RadialBlurDialog, ShapeBlurDialog, SmartBlurDialog } from './filters/blur.tsx'
import { DisplaceDialog } from './filters/distort.tsx'
import { ExtrudeDialog } from './filters/stylize.tsx'
import { MezzotintDialog } from './filters/pixelate.tsx'
import { MatchColorDialog } from './image/matchColor.tsx'
import { FocusAreaDialog } from './select/focusArea.tsx'
import { ColorLookupDialog } from './image/colorLookup.tsx'
import { EditToolbarDialog } from './prefs/toolbar.tsx'
import { StrokePathDialog } from './select/strokePath.tsx'
import { WarpTextDialog } from './layer/warpText.tsx'
import { GrayscaleDialog } from './image/grayscale.tsx'
import { DefineBrushDialog, NewBrushPresetDialog } from './edit/brushPresets.tsx'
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
  smartFilterBlend: SmartFilterBlendDialog,
  rasterizeSmart: RasterizeSmartDialog,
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
  savePrecheck: SavePrecheckDialog,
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
  rawOptions: RawOptionsDialog,
  assignProfile: AssignProfileDialog,
  convertProfile: ConvertProfileDialog,
  proofSetup: ProofSetupDialog,
  selectAndMask: SelectAndMaskDialog,
  recover: RecoverDialog,
  recoveryFiles: RecoveryFilesDialog,
  layerStyle: LayerStyleDialog,
} satisfies Record<DialogId, ComponentType>
