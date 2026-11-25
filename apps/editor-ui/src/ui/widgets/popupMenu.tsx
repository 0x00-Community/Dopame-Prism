import { Popover } from './popover.tsx'

export interface PopupItem {
  readonly label: string
  readonly run?: () => void
  readonly disabled?: boolean
  readonly check?: boolean
}

export type MenuEntry = PopupItem | 'separator'

export function PopupMenu({ items, x, y, close }: { items: readonly MenuEntry[]; x: number; y: number; close: () => void }) {
  return (
    <Popover anchor={{ x, y }} onClose={close} className="menu-list context-menu" gap={0} cues>
      {items.map((item, i) =>
        item === 'separator' ? (
          <div key={i} className="menu-separator" />
        ) : (
          <div
            key={item.label}
            className={item.disabled ? 'menu-item disabled' : 'menu-item'}
            onPointerUp={() => {
              if (item.disabled) return
              close()
              item.run?.()
            }}
          >
            <span className="menu-check" aria-hidden="true">{item.check ? '✓' : ''}</span>
            <span className="menu-label">{item.label}</span>
          </div>
        ),
      )}
    </Popover>
  )
}
