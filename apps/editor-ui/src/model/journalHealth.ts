import { formatBytes } from './memory.ts'
import type { JournalCleanup, JournalDamage, JournalHealth, KeptFile, KeptReason } from './wire/snapshot.ts'

export function damagedText(name: string, damage: Pick<JournalDamage, 'last_good_revision'>, records = 1): string {
  if (records === 0 && damage.last_good_revision === 0) {
    return `“${name}” is damaged before its first complete revision and cannot be opened. Its original recovery files were kept.`
  }
  return `“${name}” stopped at revision ${damage.last_good_revision}. Later edits may still exist; original recovery files were kept.`
}

export function fileSize(bytes: number): string {
  return bytes < 2 ** 20 ? `${Math.max(1, Math.ceil(bytes / 1024))}\u00a0KiB` : formatBytes(bytes)
}

export function recoveredFromDamage(error: unknown): boolean {
  if (!(error instanceof Error) || !('code' in error) || !('details' in error)) return false
  const details = (error as { details: unknown }).details
  return (error as { code: unknown }).code === 'INTERRUPTED' && typeof details === 'object' && details !== null && (details as { reason?: unknown }).reason === 'corrupt'
}

// Whether `document.recover` refused because the document is already open on the running worker: a recovery pass
// after a second restart meets the documents the pass before it moved to this worker.
export function openOnWorker(error: unknown, journalId: string): boolean {
  if (!(error instanceof Error) || !('code' in error) || !('reason' in error)) return false
  return (error as { code: unknown }).code === 'INVALID_ARGUMENT' && (error as { reason: unknown }).reason === `journal ${journalId} belongs to an open document`
}

export function healthText(health: JournalHealth, nameOf: (id: string) => string): string | null {
  if (health.status !== 'degraded') return null
  const lines: string[] = []
  if (health.directory) {
    lines.push(
      'The recovery folder cannot be read, so no document can be recovered and no document can be created or opened until it can. Check that the folder is readable, then restart the editor.',
    )
  }
  for (const id of health.read_only) {
    lines.push(`“${nameOf(id)}” is read-only because a change could not be written to its recovery file. Save a copy and reopen it.`)
  }
  const kept = health.kept_files.length
  if (kept > 0) {
    lines.push(`${kept} recovery ${kept === 1 ? 'file' : 'files'} that no open or listed document uses ${kept === 1 ? 'was' : 'were'} kept (${fileSize(health.kept_bytes)}). Edit > Purge > Recovery Files… can remove them.`)
  }
  if ((health.unreadable?.length ?? 0) > 0) {
    lines.push('A recovery layout could not be read; its files were kept and older recovery files were left as they were.')
  }
  if (health.undiscarded.length > 0) {
    lines.push('Recovery files of a document you discarded earlier were kept because they could not be matched to that discard.')
  }
  if (health.remove_failed.length > 0) {
    lines.push('Some recovery files of a closed or discarded document could not be removed.')
  }
  if (health.request_log === 'unsynced') {
    lines.push('The record of finished edits could not be flushed to disk. Edits that need it wait until it can be.')
  } else if (health.request_log !== 'ok') {
    lines.push('Part of the record of finished edits was damaged. Edits sent again after a restart may not be recognised.')
  }
  return lines.length > 0 ? lines.join(' ') : null
}

const REASONS: Record<KeptReason, string> = {
  quarantined: 'after damage',
  discarded: 'of a discarded document',
  'older layout': 'replaced layout',
  'damaged layout': 'unreadable layout',
  unreferenced: 'not used by any document',
  temporary: 'unfinished write',
  'cut copy': 'copy of a cut recovery file',
  'older format': 'older format',
}

export function keptReason(file: KeptFile): string {
  return file.reason ? REASONS[file.reason] : 'not used by any document'
}

export function keptTotal(files: readonly KeptFile[]): number {
  return files.reduce((sum, f) => sum + f.bytes, 0)
}

export function cleanupText(done: JournalCleanup): string {
  const n = done.removed.length
  const parts = [n === 0 ? 'No recovery files were removed.' : `Removed ${n} recovery ${n === 1 ? 'file' : 'files'} (${fileSize(done.removed_bytes)}).`]
  const kept = done.refused.length + done.failed.length
  if (kept > 0) parts.push(`${kept} ${kept === 1 ? 'file was' : 'files were'} kept because ${kept === 1 ? 'it is' : 'they are'} in use or could not be removed.`)
  return parts.join(' ')
}
