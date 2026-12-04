import { fallbackFamilies } from '../model/fontMenu.ts'
import type { FontFamily, FontsReply } from '../model/types.ts'
import { call } from '../platform/rpc.ts'

export interface FontList {
  readonly families: readonly FontFamily[]
  readonly state: 'loading' | 'ready' | 'fallback'
  readonly detail: string
}

let current: FontList = { families: fallbackFamilies(), state: 'loading', detail: '' }
let pending: Promise<FontList> | null = null
const listeners = new Set<() => void>()

function publish(next: FontList): FontList {
  current = next
  for (const l of listeners) l()
  return next
}

export function fontList(): FontList {
  return current
}

export function subscribeFonts(listener: () => void): () => void {
  listeners.add(listener)
  return () => listeners.delete(listener)
}

export function loadFonts(refresh = false): Promise<FontList> {
  if (pending && !refresh) return pending
  pending = call<FontsReply>('text.fonts', refresh ? { refresh: true } : {}).then(
    (reply) => {
      const r = reply.result
      const families = r.families.filter((f) => f.styles.length > 0)
      const detail = `${r.family_count} families, ${r.face_count} faces from ${r.source} (enumerate ${r.enumerate_ms} ms${r.cached ? ', cached' : ''}, reply ${Math.round(reply.totalMs)} ms)`
      console.log(`[fonts] ${detail}`)
      if (families.length === 0) return publish({ families: fallbackFamilies(), state: 'fallback', detail: `no installed fonts listed; ${detail}` })
      return publish({ families, state: 'ready', detail })
    },
    (error: unknown) => {
      const detail = `text.fonts failed, using the built-in list: ${error instanceof Error ? error.message : String(error)}`
      console.log(`[fonts] ${detail}`)
      return publish({ families: fallbackFamilies(), state: 'fallback', detail })
    },
  )
  return pending
}
