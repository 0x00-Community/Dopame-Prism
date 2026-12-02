import { isFilterLabel } from '../../actions/index.ts'
import { persisted } from '../../platform/storage.ts'
import { commands } from './menus.ts'

type Keys = Readonly<Record<string, string>>

export interface ShortcutOverrides {
  readonly keys: Keys
  readonly unmapped: Keys
}

const STORE_KEY = 'dopame.shortcuts.v2'
const LEGACY_KEY = 'dopame.shortcuts'

const RENAMED: Keys = {
  'Help>About Dopame PS': 'help.about',
  'View>Snap to Grid': 'view.snapTo.grid',
  'Layer>Release Clipping Mask': 'layer.createClippingMask',
  'Layer>Merge Layers': 'layer.mergeDown',
  'Layer>Merge Group': 'layer.mergeDown',
  'Layer>Unlink Layers': 'layer.linkLayers',
  'Layer>Rasterize Shape': 'layer.rasterize',
  'Layer>Rasterize Fill Content': 'layer.rasterize',
  'Layer>Rasterize Smart Object': 'layer.rasterize',
  'Layer>Layer Mask>Enable': 'layer.layerMask.toggleEnabled',
  'Layer>Layer Mask>Link': 'layer.layerMask.toggleLink',
  'Layer>Vector Mask>Enable': 'layer.vectorMask.toggleEnabled',
  'Layer>Vector Mask>Link': 'layer.vectorMask.toggleLink',
  'Layer>Layer Style>Hide All Effects': 'layer.layerStyle.toggleAllEffects',
  'Panel Menus>Channels>Gray': 'panels.channels.composite',
}

const PREFIXES: readonly (readonly [string, string])[] = [
  ['Edit>Fade ', 'edit.fade'],
  ['View>Proof Setup>Custom: ', 'view.proofSetup.workingCMYK'],
  ['Window>Workspace>Reset ', 'window.workspace.reset'],
]

const MOVED: readonly (readonly [string, string])[] = [['Layer>Align Layers to Selection>', 'Layer>Align>']]

function legacyId(path: string, ids: ReadonlyMap<string, string>): string | undefined {
  const direct = ids.get(path) ?? RENAMED[path]
  if (direct) return direct
  for (const [from, to] of MOVED) if (path.startsWith(from)) return ids.get(to + path.slice(from.length))
  for (const [prefix, id] of PREFIXES) if (path.startsWith(prefix)) return id
  const filter = /^Filter>([^>]+)$/.exec(path)
  return filter && isFilterLabel(filter[1]!) ? 'filter.lastFilter' : undefined
}

export function migrateShortcuts(legacy: Keys, ids: ReadonlyMap<string, string>): ShortcutOverrides {
  const keys: Record<string, string> = {}
  const unmapped: Record<string, string> = {}
  const entries = Object.entries(legacy).sort(([a], [b]) => Number(!ids.has(a)) - Number(!ids.has(b)))
  for (const [path, combo] of entries) {
    const id = legacyId(path, ids)
    if (id && !(id in keys)) keys[id] = combo
    else unmapped[path] = combo
  }
  return { keys, unmapped }
}

function strings(v: unknown): Record<string, string> | null {
  if (!v || typeof v !== 'object' || Array.isArray(v)) return null
  return Object.fromEntries(Object.entries(v).filter((e): e is [string, string] => typeof e[1] === 'string'))
}

const current = persisted<ShortcutOverrides | null, ShortcutOverrides>(
  STORE_KEY,
  (v) => {
    const o = v as { keys?: unknown; unmapped?: unknown } | null
    const keys = strings(o?.keys)
    return keys ? { keys, unmapped: strings(o?.unmapped) ?? {} } : null
  },
  () => null,
  (v) => ({ version: 2, keys: v.keys, unmapped: v.unmapped }),
)

const legacy = persisted<Record<string, string> | null>(LEGACY_KEY, strings, () => null)

export const UNMAPPED_REASON = 'no command matches them, or another entry for the same command was kept'

let unmapped: Keys = {}

function report(): void {
  const list = Object.entries(unmapped)
  if (list.length) console.warn(`[shortcuts] ${list.length} shortcut override(s) from an earlier version are not applied (${UNMAPPED_REASON}): ${describeUnmapped(unmapped)}`)
}

export function describeUnmapped(entries: Keys): string {
  return Object.entries(entries)
    .map(([path, keys]) => `${path.replaceAll('>', ' > ')} (${keys || 'no shortcut'})`)
    .join(', ')
}

export function loadShortcutOverrides(): Record<string, string> {
  const stored = current.load()
  if (stored) {
    unmapped = stored.unmapped
    report()
    return { ...stored.keys }
  }
  const old = legacy.load()
  if (!old) return {}
  const migrated = migrateShortcuts(old, new Map(commands().map((c) => [c.path, c.id])))
  current.save(migrated)
  unmapped = migrated.unmapped
  console.info(`[shortcuts] moved ${Object.keys(migrated.keys).length} shortcut override(s) from ${LEGACY_KEY} to ${STORE_KEY}`)
  report()
  return { ...migrated.keys }
}

export function saveShortcutOverrides(next: Keys): void {
  current.save({ keys: next, unmapped })
}

export function unmappedShortcuts(): Keys {
  return unmapped
}

export function dismissUnmappedShortcuts(keys: Keys): void {
  unmapped = {}
  current.save({ keys, unmapped })
}
