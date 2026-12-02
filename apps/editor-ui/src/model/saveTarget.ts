export type SourceFormat = 'psd' | 'psb' | 'flat'

export interface DocSource {
  readonly name: string
  readonly format: SourceFormat
}

export interface SaveRequest {
  readonly command: 'save' | 'saveAs'
  readonly docName: string
  readonly smartChild: boolean
  readonly source: DocSource | null
  readonly access: WriteAccess
}

export type WriteAccess = 'granted' | 'denied' | 'readOnly'

export type SaveTarget =
  | { readonly kind: 'smart' }
  | { readonly kind: 'inPlace'; readonly name: string }
  | { readonly kind: 'ask'; readonly suggestedName: string; readonly reason: string | null }

export function sourceFormat(fileName: string): SourceFormat {
  if (/\.psd$/i.test(fileName)) return 'psd'
  if (/\.psb$/i.test(fileName)) return 'psb'
  return 'flat'
}

function extensionOf(name: string): string {
  const dot = name.lastIndexOf('.')
  return dot > 0 ? name.slice(dot + 1).toUpperCase() : 'image'
}

export function psdName(name: string): string {
  const dot = name.lastIndexOf('.')
  const base = (dot > 0 ? name.slice(0, dot) : name).trim() || 'Untitled'
  return `${base}.psd`
}

export function saveTarget(r: SaveRequest): SaveTarget {
  if (r.command === 'save' && r.smartChild) return { kind: 'smart' }
  const suggestedName = r.source ? psdName(r.source.name) : psdName(`${r.docName}.psd`)
  if (r.command === 'saveAs' || !r.source) return { kind: 'ask', suggestedName, reason: null }
  const { name, format } = r.source
  if (format === 'psd' && r.access === 'granted') return { kind: 'inPlace', name }
  if (format === 'psd' && r.access === 'denied') return { kind: 'ask', suggestedName, reason: `Writing to ${name} wasn’t allowed, so Save asks where to save instead; pick ${name} to replace it.` }
  if (format === 'psd') return { kind: 'ask', suggestedName, reason: `${name} was opened read-only, so Save can’t write to it. Choose where to save; pick ${name} to replace it.` }
  if (format === 'psb') return { kind: 'ask', suggestedName, reason: `${name} is a Large Document (PSB) and Dopame Prism saves PSD only. Choose where to save the PSD.` }
  return { kind: 'ask', suggestedName, reason: `${name} is a ${extensionOf(name)} file, which can’t keep layers. Choose where to save it as a Photoshop document.` }
}

export function retryAfterFailure(source: DocSource, error: string): SaveTarget {
  return { kind: 'ask', suggestedName: psdName(source.name), reason: `Couldn’t write ${source.name} (${error}). Choose where to save it.` }
}
