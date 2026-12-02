import { useDebouncedPreview } from '../../hooks/workerPreview.ts'
import * as actions from '../../../actions/index.ts'
import { useSticky } from '../../hooks/sticky.ts'
import { useApp } from '../../../state/store.ts'
import type { FilterPreview } from '../../../model/types.ts'
import { ColorField, Dropdown, Field, Icon, Slider } from '../../widgets/widgets.tsx'
import { close } from '../frame.tsx'
import { FilterDialog } from './shared.tsx'
import { type Effect, SKETCH_COLORED, EFFECTS } from '../../../model/filterGallery.ts'

interface GalleryLayer {
  readonly effect: Effect
  readonly art: readonly [number, number, number]
  readonly visible: boolean
}

type Rgb3 = readonly [number, number, number]

const DEFAULTS = Object.fromEntries(EFFECTS.map((e) => [e.id, e.defaults])) as Record<Effect, readonly [number, number, number]>

function effectColors(effect: Effect, fg: Rgb3, bg: Rgb3, glow: Rgb3): Partial<FilterPreview> {
  if (SKETCH_COLORED.includes(effect)) return { foreground: [fg[0], fg[1], fg[2]], background: [bg[0], bg[1], bg[2]] }
  if (effect === 'diffuse_glow' || effect === 'colored_pencil') return { background: [bg[0], bg[1], bg[2]] }
  if (effect === 'stained_glass') return { foreground: [fg[0], fg[1], fg[2]] }
  if (effect === 'neon_glow') return { foreground: [glow[0], glow[1], glow[2]] }
  return {}
}

function useGalleryPreview(filters: readonly FilterPreview[], preview: boolean): () => void {
  const settle = useDebouncedPreview(
    [JSON.stringify(filters), preview],
    () => void actions.previewWorkerFilters(preview ? filters : null),
    () => void actions.previewWorkerFilters(null),
    300,
  )
  return () => {
    settle()
    void actions.finishWorkerFilters(filters)
    close()
  }
}

export function FilterGalleryDialog() {
  const s = useSticky()
  const [effect, setEffect] = s<Effect>('cutout')
  const [values, setValues] = s<Record<Effect, readonly [number, number, number]>>(DEFAULTS)
  const [preview, setPreview] = s(true)
  const [glow, setGlow] = s<Rgb3>([37, 116, 255])
  const seed: GalleryLayer = { effect, art: values[effect] ?? DEFAULTS[effect], visible: true }
  const [stored, setLayers] = s<readonly GalleryLayer[]>([seed])
  const [storedSel, setSelected] = s(0)
  const layers = Array.isArray(stored) && stored.length > 0 ? stored : [seed]
  const selected = Math.min(Math.max(0, storedSel), layers.length - 1)
  const current = layers[selected]!
  const def = EFFECTS.find((e) => e.id === current.effect) ?? EFFECTS[0]!
  const art = current.art ?? def.defaults
  const bg = useApp((st) => st.bg)
  const fg = useApp((st) => st.fg)
  const update = (index: number, layer: GalleryLayer) => setLayers(layers.map((l, k) => (k === index ? layer : l)))
  const setArt = (next: readonly [number, number, number]) => {
    update(selected, { ...current, art: next })
    setValues({ ...values, [def.id]: next })
  }
  const filters: FilterPreview[] = layers
    .filter((l) => l.visible)
    .map((l) => ({ kind: l.effect, radius: 1, art: l.art, ...effectColors(l.effect, fg, bg, glow) }))
  const ok = useGalleryPreview(filters, preview)
  const categories = [...new Set(EFFECTS.map((e) => e.category))]
  const labelOf = (id: Effect) => EFFECTS.find((e) => e.id === id)?.label ?? id
  return (
    <FilterDialog title={`Filter Gallery — ${def.label}`} preview={preview} setPreview={setPreview} ok={ok}>
      <div className="gallery-body">
        <div className="gallery-list">
          {categories.map((c) => (
            <div key={c}>
              <div className="gallery-category">{c}</div>
              {EFFECTS.filter((e) => e.category === c).map((e) => (
                <div
                  key={e.id}
                  className={e.id === current.effect ? 'gallery-effect selected' : 'gallery-effect'}
                  onPointerUp={() => {
                    setEffect(e.id)
                    update(selected, { ...current, effect: e.id, art: values[e.id] ?? e.defaults })
                  }}
                >
                  {e.label}
                </div>
              ))}
            </div>
          ))}
        </div>
        <div className="gallery-settings">
          {def.rows.map((r, i) => (
            <Field key={r.label} label={`${r.label}:`}>
              {r.options ? (
                <Dropdown<string>
                  value={String(art[i] ?? 0)}
                  options={r.options.map((label, k) => ({ id: String(k), label }))}
                  width={180}
                  onChange={(v) => {
                    const next = [...art] as [number, number, number]
                    next[i] = Number(v)
                    setArt(next)
                  }}
                />
              ) : (
                <Slider
                  value={art[i]!}
                  min={r.min}
                  max={r.max}
                  format={(v) => `${v}`}
                  onChange={(v) => {
                    const next = [...art] as [number, number, number]
                    next[i] = v
                    setArt(next)
                  }}
                  width={180}
                />
              )}
            </Field>
          ))}
          {def.id === 'neon_glow' ? (
            <Field label="Glow Color:">
              <ColorField value={[glow[0], glow[1], glow[2]]} onChange={(c) => setGlow([c[0], c[1], c[2]])} />
            </Field>
          ) : null}
          <div className="gallery-layers">
            {layers
              .map((l, k) => ({ l, k }))
              .reverse()
              .map(({ l, k }) => (
                <div key={k} className={k === selected ? 'gallery-layer selected' : 'gallery-layer'} onPointerUp={() => setSelected(k)}>
                  <span
                    className={l.visible ? 'gallery-eye on' : 'gallery-eye'}
                    title="Show or hide this effect"
                    onPointerUp={(e) => {
                      e.stopPropagation()
                      update(k, { ...l, visible: !l.visible })
                    }}
                  >
                    <Icon name="eye" size={14} />
                  </span>
                  <span>{labelOf(l.effect)}</span>
                </div>
              ))}
            <div className="gallery-layer-actions">
              <button
                title="New effect layer"
                onPointerUp={() => {
                  const next = [...layers.slice(0, selected + 1), { ...current }, ...layers.slice(selected + 1)]
                  setLayers(next)
                  setSelected(selected + 1)
                }}
              >
                New
              </button>
              <button
                title="Delete effect layer"
                disabled={layers.length < 2}
                onPointerUp={() => {
                  if (layers.length < 2) return
                  setLayers(layers.filter((_, k) => k !== selected))
                  setSelected(Math.max(0, selected - 1))
                }}
              >
                Delete
              </button>
            </div>
          </div>
        </div>
      </div>
    </FilterDialog>
  )
}
