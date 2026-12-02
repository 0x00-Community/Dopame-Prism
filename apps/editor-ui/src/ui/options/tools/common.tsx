import * as actions from '../../../actions/index.ts'
import { store, type ToolId } from '../../../state/store.ts'
import { Field, Slider } from '../../widgets/widgets.tsx'

export interface ToolOptionsProps {
  readonly tool: ToolId
  readonly onLayout: () => void
}

export function SizeField({ size }: { size: number }) {
  return (
    <Field label="Size:">
      <Slider value={size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
    </Field>
  )
}

export function HardnessField({ hardness }: { hardness: number }) {
  return (
    <Field label="Hardness:">
      <Slider value={Math.round(hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={90} />
    </Field>
  )
}

export function SelectAndMaskButton({ disabled }: { disabled: boolean }) {
  return (
    <button className="small" disabled={disabled} onClick={() => store.set({ dialog: 'selectAndMask' })}>
      Select and Mask…
    </button>
  )
}

export function ViewButtons() {
  return (
    <>
      <button className="small" onClick={() => actions.actualPixels()}>
        100%
      </button>
      <button className="small" onClick={() => actions.fit()}>
        Fit Screen
      </button>
      <button className="small" onClick={() => actions.fillScreen()}>
        Fill Screen
      </button>
    </>
  )
}
