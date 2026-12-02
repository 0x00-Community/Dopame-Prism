import { useEffect, useMemo, useRef, useState } from 'react'
import { setTool } from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { menus, type MenuEntry } from '../../app/menus.ts'
import { TOOLS } from '../../app/toolDefs.ts'
import { Icon, type IconName } from '../../widgets/widgets.tsx'
import { close, useCancel } from '../frame.tsx'

interface Hit {
  readonly label: string
  readonly path: string
  readonly keys?: string
  readonly icon: IconName
  readonly disabled: boolean
  readonly run: () => void
}

function flatten(entries: readonly MenuEntry[], path: string, out: Hit[]): void {
  for (const e of entries) {
    if (e === 'separator') continue
    if (e.items) {
      flatten(e.items, `${path} › ${e.label}`, out)
      continue
    }
    if (!e.run) continue
    out.push({ label: e.label.replace(/…$/, ''), path, keys: e.keys, icon: 'search', disabled: !!e.disabled, run: e.run })
  }
}

function allHits(): Hit[] {
  const out: Hit[] = []
  for (const [title, items] of menus()) flatten(items, title, out)
  for (const t of TOOLS) out.push({ label: t.label, path: 'Tools', keys: t.key, icon: t.icon, disabled: false, run: () => setTool(t.id) })
  return out
}

function score(hit: Hit, words: readonly string[]): number {
  const label = hit.label.toLowerCase()
  const path = hit.path.toLowerCase()
  let s = 0
  for (const w of words) {
    if (label.startsWith(w)) s += 6
    else if (label.split(/[\s/(-]+/).some((part) => part.startsWith(w))) s += 4
    else if (label.includes(w)) s += 2
    else if (path.includes(w)) s += 1
    else return 0
  }
  return s - (hit.disabled ? 3 : 0) - label.length / 100
}

export function SearchDialog() {
  const [query, setQuery] = useState('')
  const [index, setIndex] = useState(0)
  const input = useRef<HTMLInputElement>(null)
  const hits = useMemo(allHits, [])
  const words = query.toLowerCase().split(/\s+/).filter(Boolean)
  const results = words.length
    ? hits
        .map((h) => ({ h, s: score(h, words) }))
        .filter((r) => r.s > 0)
        .sort((a, b) => b.s - a.s)
        .slice(0, 12)
        .map((r) => r.h)
    : []
  useEffect(() => input.current?.focus(), [])
  useEffect(() => setIndex(0), [query])
  useCancel(close)
  const run = (hit: Hit | undefined) => {
    if (!hit || hit.disabled) return
    close()
    store.set({ status: `${hit.path} › ${hit.label}` })
    hit.run()
  }
  return (
    <div className="dialog-backdrop search-backdrop">
      <div className="dialog search-dialog" role="dialog" aria-label="Search">
        <div className="search-field">
          <Icon name="search" size={16} />
          <input
            ref={input}
            aria-label="Search commands and tools"
            placeholder="Search Photoshop commands and tools"
            value={query}
            onChange={(e) => setQuery(e.target.value)}
            onKeyDown={(e) => {
              e.stopPropagation()
              if (e.key === 'ArrowDown') {
                e.preventDefault()
                setIndex((i) => Math.min(results.length - 1, i + 1))
              } else if (e.key === 'ArrowUp') {
                e.preventDefault()
                setIndex((i) => Math.max(0, i - 1))
              } else if (e.key === 'Enter') {
                e.preventDefault()
                run(results[index])
              } else if (e.key === 'Escape') {
                close()
              }
            }}
          />
        </div>
        {results.length ? (
          <div className="search-results" role="listbox" aria-label="Results">
            {results.map((h, i) => (
              <div
                key={`${h.path}>${h.label}`}
                role="option"
                aria-selected={i === index}
                aria-disabled={h.disabled}
                className={['search-row', i === index ? 'active' : '', h.disabled ? 'disabled' : ''].join(' ')}
                onPointerEnter={() => setIndex(i)}
                onPointerUp={() => run(h)}
              >
                <Icon name={h.icon} size={14} />
                <span className="search-label">{h.label}</span>
                <span className="search-path muted">{h.path}</span>
                {h.keys ? <span className="search-keys muted">{h.keys}</span> : null}
              </div>
            ))}
          </div>
        ) : query ? (
          <div className="search-empty muted">No commands or tools match “{query}”</div>
        ) : (
          <div className="search-empty muted">Type to find menu commands and tools, then press Enter</div>
        )}
      </div>
    </div>
  )
}
