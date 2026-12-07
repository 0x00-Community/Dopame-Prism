import { formatBytes } from './memory.ts'
import type { JournalDamage, JournalHealth } from './wire/snapshot.ts'

export function damagedText(name: string, damage: Pick<JournalDamage, 'last_good_revision'>, records = 1): string {
  if (records === 0 && damage.last_good_revision === 0) {
    return `“${name}” is damaged before its first complete revision and cannot be opened. Its original recovery files were kept.`
  }
  return `“${name}” stopped at step ${damage.last_good_revision}. Later edits may still exist; original recovery files were kept.`
}

function fileSize(bytes: number): string {
  return bytes < 2 ** 20 ? `${Math.max(1, Math.ceil(bytes / 1024))}\u00a0KiB` : formatBytes(bytes)
}

export function recoveredFromDamage(error: unknown): boolean {
  if (!(error instanceof Error) || !('code' in error) || !('details' in error)) return false
  const details = (error as { details: unknown }).details
  return (error as { code: unknown }).code === 'INTERRUPTED' && typeof details === 'object' && details !== null && (details as { reason?: unknown }).reason === 'corrupt'
}

export function healthText(health: JournalHealth, nameOf: (id: string) => string): string | null {
  if (health.status !== 'degraded') return null
  const lines: string[] = []
  for (const id of health.read_only) {
    lines.push(`“${nameOf(id)}” is read-only because a change could not be written to its recovery file. Save a copy and reopen it.`)
  }
  const kept = health.kept_files.length
  if (kept > 0) {
    lines.push(`${kept} recovery ${kept === 1 ? 'file' : 'files'} that no open or listed document uses ${kept === 1 ? 'was' : 'were'} kept (${fileSize(health.kept_bytes)}).`)
  }
  if (health.undiscarded.length > 0) {
    lines.push('Recovery files of a document you discarded earlier were kept because they could not be matched to that discard.')
  }
  if (health.remove_failed.length > 0) {
    lines.push('Some recovery files of a closed or discarded document could not be removed.')
  }
  if (health.request_log !== 'ok') {
    lines.push('Part of the record of finished edits was damaged. Edits sent again after a restart may not be recognised.')
  }
  return lines.length > 0 ? lines.join(' ') : null
}
