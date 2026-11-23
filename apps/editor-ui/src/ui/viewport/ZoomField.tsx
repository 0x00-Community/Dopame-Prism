import * as actions from '../../core/actions.ts'

export function ZoomField({ zoom }: { zoom: number }) {
  return (
    <input
      className="zoom-field"
      defaultValue={`${+(zoom * 100).toFixed(2)}%`}
      onKeyDown={(e) => {
        e.stopPropagation()
        if (e.key === 'Enter') {
          actions.zoomTo(parseFloat((e.target as HTMLInputElement).value))
          ;(e.target as HTMLInputElement).blur()
        }
      }}
    />
  )
}
