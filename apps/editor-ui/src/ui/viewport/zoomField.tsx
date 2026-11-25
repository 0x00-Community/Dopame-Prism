import * as actions from '../../actions/index.ts'
import { NumberField } from '../widgets/widgets.tsx'

export function ZoomField({ zoom }: { zoom: number }) {
  return (
    <NumberField
      className="zoom-field"
      label="Zoom level"
      value={+(zoom * 100).toFixed(2)}
      min={1}
      max={12800}
      step={0.01}
      unit="%"
      format={(v) => String(+v.toFixed(2))}
      scrub={false}
      onChange={actions.zoomTo}
    />
  )
}
