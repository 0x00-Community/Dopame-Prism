import { useEffect, useRef } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp, useDoc } from '../../../state/store.ts'
import { DEFAULT_STYLE, MAX_INSTANCES, STYLE_PAGES, effectOfPage, instancePage, isMultiKind, moreKey, styleOf, type EffectKey, type MultiKind, type StylePage } from '../../../model/styles.ts'
import { BLEND_MODES, type BlendIfWire, type BlendMode, type KnockoutWire, type LayerStyleSpec } from '../../../model/types.ts'
import { isAdjustment, ownsPixels } from '../../../model/layerTree.ts'
import { Check, ColorField, Dropdown, Field } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'
import { EffectCheck, GlowFill, GlowQuality, GradientFields, Mode, PatternPicker, Percent, Pixels, Quality } from './styleFields.tsx'
import { BlendIfSection } from './blendIfSection.tsx'

const KNOCKOUTS: ReadonlyArray<{ id: KnockoutWire; label: string }> = [
  { id: 'none', label: 'None' },
  { id: 'shallow', label: 'Shallow' },
  { id: 'deep', label: 'Deep' },
]

export function LayerStyleDialog() {
  const doc = useDoc()
  const layer = doc?.activeLayer
  const rawPage = useApp((s) => s.stylePage)
  const inst = instancePage(rawPage)
  const page: StylePage = inst ? inst.kind : rawPage
  const keep = useDialogValues()
  const [style, setStyle] = keep<LayerStyleSpec>(() => {
    const s = styleOf(layer)
    const key = inst ? null : effectOfPage(page)
    if (key && !s[key].enabled) return { ...s, [key]: { ...s[key], enabled: true } }
    return s
  })
  const [fill, setFill] = keep(layer?.fill ?? 1)
  const [opacity, setOpacity] = keep(layer?.opacity ?? 1)
  const [blendIf, setBlendIf] = keep<BlendIfWire | null>(layer?.blend_if ?? null)
  const [knockout, setKnockout] = keep<KnockoutWire>(layer?.knockout ?? 'none')
  const committed = useRef(0)
  const pending = useRef<{ timer: ReturnType<typeof setTimeout>; run: () => void } | null>(null)
  const id = layer?.id
  const effects = !!layer && ownsPixels(layer)

  const schedule = (s: LayerStyleSpec, f: number, o: number, bi: BlendIfWire | null, ko: KnockoutWire) => {
    if (!id) return
    if (pending.current) clearTimeout(pending.current.timer)
    const run = () => {
      pending.current = null
      void actions.previewLayerStyle(id, s, f, o, committed.current === 0, bi, ko)
      committed.current++
    }
    pending.current = { timer: setTimeout(run, 120), run }
  }
  const update = (s: LayerStyleSpec, f = fill, o = opacity, bi = blendIf, ko = knockout) => {
    setStyle(s)
    setFill(f)
    setOpacity(o)
    setBlendIf(bi)
    setKnockout(ko)
    schedule(s, f, o, bi, ko)
  }
  useEffect(() => {
    const key = inst ? null : effectOfPage(page)
    if (key && !styleOf(layer)[key].enabled) schedule(style, fill, opacity, blendIf, knockout)
  }, [])

  const close = () => store.set({ dialog: null })
  const ok = () => {
    if (pending.current) {
      clearTimeout(pending.current.timer)
      pending.current.run()
    }
    actions.keepLayerStyle(style, fill, opacity, blendIf, knockout)
    const global = (['drop_shadow', 'inner_shadow', 'bevel_emboss'] as const).find((k) => style[k].enabled && usesGlobal(k))
    if (global) {
      const angle = style[global].angle
      const altitude = global === 'bevel_emboss' || (style.bevel_emboss.enabled && usesGlobal('bevel_emboss')) ? style.bevel_emboss.altitude : light.altitude
      if (angle !== light.angle || altitude !== light.altitude) actions.setGlobalLight(angle, altitude)
    }
    close()
  }
  const cancel = () => {
    if (pending.current) clearTimeout(pending.current.timer)
    pending.current = null
    close()
    if (committed.current > 0) void actions.cancelLayerStyle()
  }
  if (!layer) return null
  const set = <K extends EffectKey>(key: K, patch: Partial<LayerStyleSpec[K]>) => {
    if (inst && key === inst.kind) {
      const list = [...(style[moreKey(inst.kind)] ?? [])] as Record<string, unknown>[]
      list[inst.index] = { ...list[inst.index], ...patch }
      update({ ...style, [moreKey(inst.kind)]: list })
      return
    }
    update({ ...style, [key]: { ...style[key], ...patch } })
  }
  const stack = (k: MultiKind): Record<string, unknown>[] => [style[k], ...(style[moreKey(k)] ?? [])] as Record<string, unknown>[]
  const restack = (k: MultiKind, list: Record<string, unknown>[], at: number) => {
    update({ ...style, [k]: list[0], [moreKey(k)]: list.slice(1) } as LayerStyleSpec)
    store.set({ stylePage: at === 0 ? k : (`${k}~${at - 1}` as StylePage) })
  }
  const position = (p: StylePage): number => (instancePage(p)?.index ?? -1) + 1
  const addInstance = (k: MultiKind, at: number) => {
    const list = stack(k)
    if (list.length >= MAX_INSTANCES) return
    list.splice(at + 1, 0, { ...DEFAULT_STYLE[k], enabled: true })
    restack(k, list, at + 1)
  }
  const moveInstance = (k: MultiKind, at: number, by: number) => {
    const list = stack(k)
    const to = at + by
    if (to < 0 || to >= list.length) return
    ;[list[at], list[to]] = [list[to]!, list[at]!]
    restack(k, list, to)
  }
  const removeInstance = (k: MultiKind, at: number) => {
    const list = stack(k)
    if (list.length <= 1) return
    list.splice(at, 1)
    restack(k, list, Math.max(0, at - 1))
  }
  const light = doc?.snapshot.global_light ?? { angle: 120, altitude: 30 }
  const usesGlobal = (k: 'drop_shadow' | 'inner_shadow' | 'bevel_emboss') => style[k].use_global_light !== false
  const setAngle = (k: 'drop_shadow' | 'inner_shadow' | 'bevel_emboss', angle: number) => {
    if (!usesGlobal(k) || inst) return set(k, { angle })
    const next = { ...style }
    for (const g of ['drop_shadow', 'inner_shadow', 'bevel_emboss'] as const) if (usesGlobal(g) || g === k) next[g] = { ...next[g], angle } as never
    update(next)
  }
  const globalToggle = (k: 'drop_shadow' | 'inner_shadow' | 'bevel_emboss') => (
    <Check
      label="Use Global Light"
      checked={usesGlobal(k)}
      onChange={(on) => set(k, (on ? { use_global_light: true, angle: light.angle, ...(k === 'bevel_emboss' ? { altitude: light.altitude } : {}) } : { use_global_light: false }) as never)}
    />
  )
  const select = (p: StylePage) => {
    store.set({ stylePage: p })
    const key = effectOfPage(p)
    if (p === 'bevel_contour') update({ ...style, bevel_emboss: { ...style.bevel_emboss, enabled: true, contour_enabled: true } })
    else if (p === 'bevel_texture') update({ ...style, bevel_emboss: { ...style.bevel_emboss, enabled: true, texture: { ...texture, enabled: true } } })
    else if (key && !instancePage(p) && !style[key].enabled) update({ ...style, [key]: { ...style[key], enabled: true } })
  }
  const texture = style.bevel_emboss.texture ?? DEFAULT_STYLE.bevel_emboss.texture!
  const s: LayerStyleSpec = inst ? ({ ...style, [inst.kind]: style[moreKey(inst.kind)]?.[inst.index] ?? DEFAULT_STYLE[inst.kind] } as LayerStyleSpec) : style
  const multi = isMultiKind(page) ? page : null
  const instanceRow = (k: MultiKind, at: number, label: string) => {
    const id = (at === 0 ? k : `${k}~${at - 1}`) as StylePage
    const effect = stack(k)[at] as { enabled: boolean }
    const toggle = (enabled: boolean) => {
      const list = stack(k)
      list[at] = { ...list[at], enabled }
      update({ ...style, [k]: list[0], [moreKey(k)]: list.slice(1) } as LayerStyleSpec)
    }
    return (
      <div key={id} className={id === rawPage ? 'layer-style-item active' : 'layer-style-item'} data-instance={id} onPointerDown={() => select(id)}>
        <span
          className={effect.enabled ? 'check-box on' : 'check-box'}
          role="checkbox"
          aria-checked={effect.enabled}
          onPointerDown={(e) => e.stopPropagation()}
          onPointerUp={() => toggle(!effect.enabled)}
        >
          {effect.enabled ? '✓' : ''}
        </span>
        <span className="layer-style-label">{label}</span>
        <span
          className="layer-style-add"
          role="button"
          title={`Add another ${label} (up to ${MAX_INSTANCES})`}
          onPointerDown={(e) => e.stopPropagation()}
          onPointerUp={() => addInstance(k, at)}
        >
          +
        </span>
      </div>
    )
  }
  return (
    <DialogFrame title="Layer Style" className="wide layer-style" body="layer-style-body" buttons={{ ok, cancel }}>
      <div className="layer-style-list">
        {STYLE_PAGES.filter((p) => effects || p.id === 'blending').flatMap((p) => {
          if (isMultiKind(p.id)) {
            const k = p.id
            const count = stack(k).length
            return Array.from({ length: count }, (_, i) => instanceRow(k, count - 1 - i, p.label))
          }
          const row = (
            <div key={p.id} className={p.id === page ? 'layer-style-item active' : 'layer-style-item'} onPointerDown={() => select(p.id)}>
              {p.id === 'blending' ? (
                <span className="layer-style-check" />
              ) : (
                <EffectCheck id={p.id as EffectKey} checked={style[p.id as EffectKey].enabled} onChange={(key, enabled) => update({ ...style, [key]: { ...style[key], enabled } })} />
              )}
              <span>{p.label}</span>
            </div>
          )
          if (p.id !== 'bevel_emboss') return [row]
          const on = !!s.bevel_emboss.contour_enabled
          return [
            row,
            <div key="bevel_contour" className={page === 'bevel_contour' ? 'layer-style-item sub active' : 'layer-style-item sub'} onPointerDown={() => select('bevel_contour')}>
              <span
                className={on ? 'check-box on' : 'check-box'}
                role="checkbox"
                aria-checked={on}
                onPointerDown={(e) => e.stopPropagation()}
                onPointerUp={() => set('bevel_emboss', on ? { contour_enabled: false } : { enabled: true, contour_enabled: true })}
              >
                {on ? '✓' : ''}
              </span>
              <span>Contour</span>
            </div>,
            <div key="bevel_texture" className={page === 'bevel_texture' ? 'layer-style-item sub active' : 'layer-style-item sub'} onPointerDown={() => select('bevel_texture')}>
              <span
                className={texture.enabled ? 'check-box on' : 'check-box'}
                role="checkbox"
                aria-checked={texture.enabled}
                onPointerDown={(e) => e.stopPropagation()}
                onPointerUp={() => set('bevel_emboss', texture.enabled ? { texture: { ...texture, enabled: false } } : { enabled: true, texture: { ...texture, enabled: true } })}
              >
                {texture.enabled ? '✓' : ''}
              </span>
              <span>Texture</span>
            </div>,
          ]
        })}
        {multi ? (
          <div className="layer-style-arrange">
            <span role="button" title="Move effect up" onPointerUp={() => moveInstance(multi, position(rawPage), 1)}>
              ▲
            </span>
            <span role="button" title="Move effect down" onPointerUp={() => moveInstance(multi, position(rawPage), -1)}>
              ▼
            </span>
            <span role="button" title="Delete effect" onPointerUp={() => removeInstance(multi, position(rawPage))}>
              🗑
            </span>
          </div>
        ) : null}
      </div>
      <div className="dialog-body column adjust layer-style-page">
        {page === 'blending' ? (
          <>
            <span className="muted">General Blending</span>
            <Percent label="Opacity:" value={opacity} onChange={(v) => update(s, fill, v)} />
            <span className="muted">Advanced Blending</span>
            {effects ? <Percent label="Fill Opacity:" value={fill} onChange={(v) => update(s, v, opacity)} /> : null}
            {!isAdjustment(layer) ? (
              <Field label="Knockout:">
                <Dropdown<KnockoutWire> value={knockout} options={KNOCKOUTS} width={110} onChange={(ko) => update(s, fill, opacity, blendIf, ko)} />
              </Field>
            ) : null}
            <BlendIfSection value={blendIf} onChange={(bi) => update(s, fill, opacity, bi)} />
          </>
        ) : null}
        {page === 'drop_shadow' ? (
          <>
            <Mode value={s.drop_shadow.mode} onChange={(mode) => set('drop_shadow', { mode })} />
            <Field label="Color:">
              <ColorField value={s.drop_shadow.color} onChange={(color) => set('drop_shadow', { color })} />
            </Field>
            <Percent label="Opacity:" value={s.drop_shadow.opacity} onChange={(opacity) => set('drop_shadow', { opacity })} />
            <Pixels label="Angle:" value={s.drop_shadow.angle} min={-180} max={180} unit="°" onChange={(angle) => setAngle('drop_shadow', angle)} />
            {globalToggle('drop_shadow')}
            <Pixels label="Distance:" value={s.drop_shadow.distance} min={0} max={100} onChange={(distance) => set('drop_shadow', { distance })} />
            <Pixels label="Spread:" value={s.drop_shadow.spread} min={0} max={100} unit="%" onChange={(spread) => set('drop_shadow', { spread })} />
            <Pixels label="Size:" value={s.drop_shadow.size} min={0} max={250} onChange={(size) => set('drop_shadow', { size })} />
            <span className="muted">Quality</span>
            <Quality contour={s.drop_shadow.contour} antiAliased={!!s.drop_shadow.anti_aliased} onChange={(patch) => set('drop_shadow', patch)} />
            <Percent label="Noise:" value={s.drop_shadow.noise ?? 0} onChange={(noise) => set('drop_shadow', { noise })} />
          </>
        ) : null}
        {page === 'stroke' ? (
          <>
            <Pixels label="Size:" value={s.stroke.size} min={1} max={250} onChange={(size) => set('stroke', { size })} />
            <Field label="Position:">
              <Dropdown<'outside' | 'inside' | 'center'>
                value={s.stroke.position}
                options={[
                  { id: 'outside', label: 'Outside' },
                  { id: 'inside', label: 'Inside' },
                  { id: 'center', label: 'Center' },
                ]}
                width={150}
                onChange={(position) => set('stroke', { position })}
              />
            </Field>
            <Mode value={s.stroke.mode} onChange={(mode) => set('stroke', { mode })} />
            <Percent label="Opacity:" value={s.stroke.opacity} onChange={(opacity) => set('stroke', { opacity })} />
            <Field label="Fill Type:">
              <Dropdown<'color' | 'gradient' | 'pattern'>
                value={s.stroke.fill_type ?? 'color'}
                options={[
                  { id: 'color', label: 'Color' },
                  { id: 'gradient', label: 'Gradient' },
                  { id: 'pattern', label: 'Pattern' },
                ]}
                width={150}
                onChange={(fill_type) => {
                  const first = store.state.patterns[0]
                  const needs = fill_type === 'pattern' && !s.stroke.pattern?.w && first
                  set('stroke', { fill_type, ...(needs ? { pattern: { pattern_id: first.id, w: first.w, h: first.h, scale: s.stroke.pattern?.scale ?? 100 } } : {}) })
                }}
              />
            </Field>
            {(s.stroke.fill_type ?? 'color') === 'color' ? (
              <Field label="Color:">
                <ColorField value={s.stroke.color} onChange={(color) => set('stroke', { color })} />
              </Field>
            ) : s.stroke.fill_type === 'pattern' ? (
              <>
                <Field label="Pattern:">
                  <PatternPicker selected={s.stroke.pattern?.pattern_id} onPick={(p) => set('stroke', { pattern: { ...(s.stroke.pattern ?? DEFAULT_STYLE.stroke.pattern!), pattern_id: p.id, w: p.w, h: p.h } })} />
                </Field>
                <Pixels
                  label="Scale:"
                  value={s.stroke.pattern?.scale ?? 100}
                  min={1}
                  max={1000}
                  unit="%"
                  onChange={(scale) => set('stroke', { pattern: { ...(s.stroke.pattern ?? DEFAULT_STYLE.stroke.pattern!), scale } })}
                />
              </>
            ) : (
              <GradientFields
                value={s.stroke.gradient ?? DEFAULT_STYLE.stroke.gradient!}
                onChange={(patch) => set('stroke', { gradient: { ...(s.stroke.gradient ?? DEFAULT_STYLE.stroke.gradient!), ...patch } })}
              />
            )}
          </>
        ) : null}
        {page === 'outer_glow' ? (
          <>
            <span className="muted">Structure</span>
            <Mode value={s.outer_glow.mode} onChange={(mode) => set('outer_glow', { mode })} />
            <Percent label="Opacity:" value={s.outer_glow.opacity} onChange={(opacity) => set('outer_glow', { opacity })} />
            <Percent label="Noise:" value={s.outer_glow.noise ?? 0} onChange={(noise) => set('outer_glow', { noise })} />
            <GlowFill value={s.outer_glow} onChange={(patch) => set('outer_glow', patch)} />
            <span className="muted">Elements</span>
            <Pixels label="Spread:" value={s.outer_glow.spread} min={0} max={100} unit="%" onChange={(spread) => set('outer_glow', { spread })} />
            <Pixels label="Size:" value={s.outer_glow.size} min={0} max={250} onChange={(size) => set('outer_glow', { size })} />
            <span className="muted">Quality</span>
            <GlowQuality value={s.outer_glow} onChange={(patch) => set('outer_glow', patch)} />
          </>
        ) : null}
        {page === 'inner_shadow' ? (
          <>
            <Mode value={s.inner_shadow.mode} onChange={(mode) => set('inner_shadow', { mode })} />
            <Field label="Color:">
              <ColorField value={s.inner_shadow.color} onChange={(color) => set('inner_shadow', { color })} />
            </Field>
            <Percent label="Opacity:" value={s.inner_shadow.opacity} onChange={(opacity) => set('inner_shadow', { opacity })} />
            <Pixels label="Angle:" value={s.inner_shadow.angle} min={-180} max={180} unit="°" onChange={(angle) => setAngle('inner_shadow', angle)} />
            {globalToggle('inner_shadow')}
            <Pixels label="Distance:" value={s.inner_shadow.distance} min={0} max={100} onChange={(distance) => set('inner_shadow', { distance })} />
            <Pixels label="Choke:" value={s.inner_shadow.choke} min={0} max={100} unit="%" onChange={(choke) => set('inner_shadow', { choke })} />
            <Pixels label="Size:" value={s.inner_shadow.size} min={0} max={250} onChange={(size) => set('inner_shadow', { size })} />
            <span className="muted">Quality</span>
            <Quality contour={s.inner_shadow.contour} antiAliased={!!s.inner_shadow.anti_aliased} onChange={(patch) => set('inner_shadow', patch)} />
            <Percent label="Noise:" value={s.inner_shadow.noise ?? 0} onChange={(noise) => set('inner_shadow', { noise })} />
          </>
        ) : null}
        {page === 'satin' ? (
          <>
            <Mode value={s.satin.mode} onChange={(mode) => set('satin', { mode })} />
            <Field label="Color:">
              <ColorField value={s.satin.color} onChange={(color) => set('satin', { color })} />
            </Field>
            <Percent label="Opacity:" value={s.satin.opacity} onChange={(opacity) => set('satin', { opacity })} />
            <Pixels label="Angle:" value={s.satin.angle} min={-180} max={180} unit="°" onChange={(angle) => set('satin', { angle })} />
            <Pixels label="Distance:" value={s.satin.distance} min={1} max={250} onChange={(distance) => set('satin', { distance })} />
            <Pixels label="Size:" value={s.satin.size} min={0} max={250} onChange={(size) => set('satin', { size })} />
            <Quality contour={s.satin.contour} antiAliased={s.satin.anti_aliased !== false} onChange={(patch) => set('satin', patch)} />
            <Check label="Invert" checked={s.satin.invert} onChange={(invert) => set('satin', { invert })} />
          </>
        ) : null}
        {page === 'bevel_emboss' ? (
          <>
            <span className="muted">Structure</span>
            <Field label="Style:">
              <Dropdown<'inner_bevel' | 'outer_bevel' | 'emboss' | 'pillow_emboss'>
                value={s.bevel_emboss.style}
                options={[
                  { id: 'outer_bevel', label: 'Outer Bevel' },
                  { id: 'inner_bevel', label: 'Inner Bevel' },
                  { id: 'emboss', label: 'Emboss' },
                  { id: 'pillow_emboss', label: 'Pillow Emboss' },
                ]}
                width={150}
                onChange={(v) => set('bevel_emboss', { style: v })}
              />
            </Field>
            <Field label="Technique:">
              <Dropdown<'smooth' | 'chisel_hard' | 'chisel_soft'>
                value={s.bevel_emboss.technique ?? 'smooth'}
                options={[
                  { id: 'smooth', label: 'Smooth' },
                  { id: 'chisel_hard', label: 'Chisel Hard' },
                  { id: 'chisel_soft', label: 'Chisel Soft' },
                ]}
                width={150}
                onChange={(technique) => set('bevel_emboss', { technique })}
              />
            </Field>
            <Pixels label="Depth:" value={s.bevel_emboss.depth} min={1} max={1000} unit="%" onChange={(depth) => set('bevel_emboss', { depth })} />
            <Field label="Direction:">
              <Dropdown<'up' | 'down'>
                value={s.bevel_emboss.direction}
                options={[
                  { id: 'up', label: 'Up' },
                  { id: 'down', label: 'Down' },
                ]}
                width={150}
                onChange={(direction) => set('bevel_emboss', { direction })}
              />
            </Field>
            <Pixels label="Size:" value={s.bevel_emboss.size} min={0} max={250} onChange={(size) => set('bevel_emboss', { size })} />
            <Pixels label="Soften:" value={s.bevel_emboss.soften} min={0} max={16} onChange={(soften) => set('bevel_emboss', { soften })} />
            <span className="muted">Shading</span>
            <Pixels label="Angle:" value={s.bevel_emboss.angle} min={-180} max={180} unit="°" onChange={(angle) => setAngle('bevel_emboss', angle)} />
            {globalToggle('bevel_emboss')}
            <Pixels label="Altitude:" value={s.bevel_emboss.altitude} min={0} max={90} unit="°" onChange={(altitude) => set('bevel_emboss', { altitude })} />
            <Quality
              label="Gloss Contour:"
              contour={s.bevel_emboss.gloss_contour}
              antiAliased={!!s.bevel_emboss.gloss_anti_aliased}
              onChange={(patch) => set('bevel_emboss', { ...(patch.contour ? { gloss_contour: patch.contour } : {}), ...(patch.anti_aliased !== undefined ? { gloss_anti_aliased: patch.anti_aliased } : {}) })}
            />
            <Field label="Highlight:">
              <Dropdown<BlendMode> value={s.bevel_emboss.highlight_mode} options={BLEND_MODES} width={120} onChange={(highlight_mode) => set('bevel_emboss', { highlight_mode })} />
              <ColorField value={s.bevel_emboss.highlight_color} onChange={(highlight_color) => set('bevel_emboss', { highlight_color })} />
            </Field>
            <Percent label="Opacity:" value={s.bevel_emboss.highlight_opacity} onChange={(highlight_opacity) => set('bevel_emboss', { highlight_opacity })} />
            <Field label="Shadow:">
              <Dropdown<BlendMode> value={s.bevel_emboss.shadow_mode} options={BLEND_MODES} width={120} onChange={(shadow_mode) => set('bevel_emboss', { shadow_mode })} />
              <ColorField value={s.bevel_emboss.shadow_color} onChange={(shadow_color) => set('bevel_emboss', { shadow_color })} />
            </Field>
            <Percent label="Opacity:" value={s.bevel_emboss.shadow_opacity} onChange={(shadow_opacity) => set('bevel_emboss', { shadow_opacity })} />
          </>
        ) : null}
        {page === 'inner_glow' ? (
          <>
            <span className="muted">Structure</span>
            <Mode value={s.inner_glow.mode} onChange={(mode) => set('inner_glow', { mode })} />
            <Percent label="Opacity:" value={s.inner_glow.opacity} onChange={(opacity) => set('inner_glow', { opacity })} />
            <Percent label="Noise:" value={s.inner_glow.noise ?? 0} onChange={(noise) => set('inner_glow', { noise })} />
            <GlowFill value={s.inner_glow} onChange={(patch) => set('inner_glow', patch)} />
            <span className="muted">Elements</span>
            <Field label="Source:">
              <Dropdown<'edge' | 'center'>
                value={s.inner_glow.source}
                options={[
                  { id: 'center', label: 'Center' },
                  { id: 'edge', label: 'Edge' },
                ]}
                width={150}
                onChange={(source) => set('inner_glow', { source })}
              />
            </Field>
            <Pixels label="Choke:" value={s.inner_glow.choke} min={0} max={100} unit="%" onChange={(choke) => set('inner_glow', { choke })} />
            <Pixels label="Size:" value={s.inner_glow.size} min={0} max={250} onChange={(size) => set('inner_glow', { size })} />
            <span className="muted">Quality</span>
            <GlowQuality value={s.inner_glow} onChange={(patch) => set('inner_glow', patch)} />
          </>
        ) : null}
        {page === 'gradient_overlay' ? (
          <>
            <Mode value={s.gradient_overlay.mode} onChange={(mode) => set('gradient_overlay', { mode })} />
            <Percent label="Opacity:" value={s.gradient_overlay.opacity} onChange={(opacity) => set('gradient_overlay', { opacity })} />
            <GradientFields value={s.gradient_overlay} onChange={(patch) => set('gradient_overlay', patch)} />
          </>
        ) : null}
        {page === 'pattern_overlay' ? (
          <>
            <Mode value={s.pattern_overlay.mode} onChange={(mode) => set('pattern_overlay', { mode })} />
            <Percent label="Opacity:" value={s.pattern_overlay.opacity} onChange={(opacity) => set('pattern_overlay', { opacity })} />
            <Field label="Pattern:">
              <PatternPicker selected={s.pattern_overlay.pattern_id} onPick={(p) => set('pattern_overlay', { pattern_id: p.id, w: p.w, h: p.h })} />
            </Field>
            <Pixels label="Scale:" value={s.pattern_overlay.scale} min={1} max={1000} unit="%" onChange={(scale) => set('pattern_overlay', { scale })} />
          </>
        ) : null}
        {page === 'color_overlay' ? (
          <>
            <Mode value={s.color_overlay.mode} onChange={(mode) => set('color_overlay', { mode })} />
            <Field label="Color:">
              <ColorField value={s.color_overlay.color} onChange={(color) => set('color_overlay', { color })} />
            </Field>
            <Percent label="Opacity:" value={s.color_overlay.opacity} onChange={(opacity) => set('color_overlay', { opacity })} />
          </>
        ) : null}
        {page === 'bevel_contour' ? (
          <>
            <span className="muted">Elements</span>
            <Quality
              contour={s.bevel_emboss.contour}
              antiAliased={!!s.bevel_emboss.contour_anti_aliased}
              onChange={(patch) => set('bevel_emboss', { ...(patch.contour ? { contour: patch.contour } : {}), ...(patch.anti_aliased !== undefined ? { contour_anti_aliased: patch.anti_aliased } : {}) })}
            />
          </>
        ) : null}
        {page === 'bevel_texture' ? (
          <>
            <span className="muted">Elements</span>
            <Field label="Pattern:">
              <PatternPicker selected={texture.pattern_id} onPick={(p) => set('bevel_emboss', { texture: { ...texture, pattern_id: p.id, w: p.w, h: p.h } })} />
            </Field>
            <Pixels label="Scale:" value={texture.scale} min={1} max={1000} unit="%" onChange={(scale) => set('bevel_emboss', { texture: { ...texture, scale } })} />
            <Pixels label="Depth:" value={texture.depth} min={-1000} max={1000} unit="%" onChange={(depth) => set('bevel_emboss', { texture: { ...texture, depth } })} />
            <Check label="Invert" checked={texture.invert} onChange={(invert) => set('bevel_emboss', { texture: { ...texture, invert } })} />
            <Check label="Link with Layer" checked={texture.link} onChange={(link) => set('bevel_emboss', { texture: { ...texture, link } })} />
          </>
        ) : null}
        {page !== 'blending' && page !== 'bevel_contour' && page !== 'bevel_texture' ? (
          <div className="dialog-form">
            <button onPointerUp={() => set(page as EffectKey, { ...DEFAULT_STYLE[page as EffectKey], enabled: true })}>Reset to Default</button>
          </div>
        ) : null}
      </div>
    </DialogFrame>
  )
}
