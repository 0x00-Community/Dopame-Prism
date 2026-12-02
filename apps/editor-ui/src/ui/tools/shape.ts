import { PathOptions } from '../options/tools/path.tsx'
import { CustomShapeOptions, ShapeOptions } from '../options/tools/shape.tsx'
import { curvaturePen, editAnchor, pathSelect, pen } from '../viewport/gestures/paths.ts'
import { freeformPen } from '../viewport/gestures/select.ts'
import { drawCustomShape, drawShape } from '../viewport/gestures/shapes.ts'
import { tools } from './descriptor.ts'

export const SHAPE_TOOLS = {
  ...tools(['pathSelect', 'directSelect'], pathSelect, PathOptions, ['brush']),
  ...tools(['addAnchor', 'deleteAnchor', 'convertPoint'], editAnchor, PathOptions, ['brush']),
  ...tools(['pen'], pen, PathOptions, ['brush']),
  ...tools(['freeformPen'], freeformPen, PathOptions, ['brush']),
  ...tools(['curvaturePen'], curvaturePen, PathOptions, ['brush']),
  ...tools(['rectangle', 'roundedRect', 'triangleShape', 'lineShape'], drawShape, ShapeOptions, ['brush'], true),
  ...tools(['ellipseShape', 'polygonShape'], drawShape, ShapeOptions, ['select'], true),
  ...tools(['customShape'], drawCustomShape, CustomShapeOptions, ['brush'], true),
}
