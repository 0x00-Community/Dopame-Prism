import type { CustomShape } from '../../state/presets/customShapes.ts'
import { SubpathShapes } from '../panels/thumb.tsx'

export function ShapeIcon({ shape, size }: { shape: CustomShape; size: number }) {
  const w = shape.aspect >= 1 ? size : size * shape.aspect
  const h = shape.aspect >= 1 ? size / shape.aspect : size
  return (
    <svg width={size} height={size} viewBox={`${-(size - w) / 2} ${-(size - h) / 2} ${size} ${size}`} className="shape-icon">
      <g transform={`scale(${w} ${h})`}>
        <SubpathShapes subpaths={shape.subpaths} fill="currentColor" hole="var(--panel, #323232)" />
      </g>
    </svg>
  )
}

export function ShapeGrid({
  shapes,
  current,
  onPick,
  className = 'shape-grid',
}: {
  shapes: readonly CustomShape[]
  current: string
  onPick: (shape: CustomShape, e: { altKey: boolean }) => void
  className?: string
}) {
  return (
    <div className={className} role="listbox" aria-label="Custom shapes">
      {shapes.map((shape) => (
        <span
          key={shape.id}
          role="option"
          aria-selected={shape.id === current}
          aria-label={shape.name}
          title={shape.user ? `${shape.name} (⌥-click to delete)` : shape.name}
          className={shape.id === current ? 'shape-cell active' : 'shape-cell'}
          onPointerDown={(e) => onPick(shape, e)}
        >
          <ShapeIcon shape={shape} size={30} />
        </span>
      ))}
    </div>
  )
}
