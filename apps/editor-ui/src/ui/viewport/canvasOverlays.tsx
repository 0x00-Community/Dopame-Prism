import { memo } from 'react'
import { CropOverlay, PerspectiveCropOverlay } from '../overlays/crop.tsx'
import { ArtboardOverlay } from '../overlays/artboard.tsx'
import { TextOverlay } from '../overlays/text.tsx'
import { SelectionOverlay } from '../overlays/selection.tsx'
import { PathOverlay } from '../overlays/path.tsx'
import { TypePathOverlay } from '../overlays/typePath.tsx'
import { TransformOverlay } from '../overlays/transform.tsx'
import { WarpOverlay } from '../overlays/warp.tsx'
import { TiltShiftOverlay } from '../overlays/tiltShift.tsx'
import { IrisOverlay } from '../overlays/iris.tsx'
import { PuppetOverlay } from '../overlays/puppet.tsx'
import { PerspectiveWarpOverlay } from '../overlays/perspectiveWarp.tsx'
import { AnnotationOverlay } from '../overlays/annotation.tsx'
import { ContentAwareFillOverlay } from '../overlays/contentAwareFill.tsx'
import { RemoveStrokesOverlay } from '../overlays/removeStrokes.tsx'
import { SelectMaskOverlay } from '../overlays/selectMask.tsx'
import { FieldBlurOverlay } from '../overlays/fieldBlur.tsx'
import { GuideOverlay } from '../overlays/guide.tsx'
import { SymmetryOverlay } from '../overlays/symmetry.tsx'

export const CanvasOverlays = memo(function CanvasOverlays() {
  return (
    <>
      <TransformOverlay />
      <WarpOverlay />
      <TiltShiftOverlay />
      <IrisOverlay />
      <PuppetOverlay />
      <PerspectiveWarpOverlay />
      <AnnotationOverlay />
      <ContentAwareFillOverlay />
      <RemoveStrokesOverlay />
      <SelectMaskOverlay />
      <FieldBlurOverlay />
      <SelectionOverlay />
      <PathOverlay />
      <TypePathOverlay />
      <ArtboardOverlay />
      <GuideOverlay />
      <SymmetryOverlay />
      <CropOverlay />
      <PerspectiveCropOverlay />
      <TextOverlay />
    </>
  )
})
