export type RequestStatus = 'committed' | 'rejected' | 'unknown' | 'in_progress' | 'uncertain'

export type RetryResult = 'applied' | 'refused'

export interface LostCommitPorts {
  readonly status: () => Promise<RequestStatus>
  readonly retry: () => Promise<RetryResult>
  readonly wait: (ms: number) => Promise<void>
  // Whether a failure was the worker exiting again: the edit is then settled after that restart, not here.
  readonly exited?: (error: unknown) => boolean
}

export type LostCommitOutcome =
  | 'kept'
  | 'applied again'
  | 'applied after restart'
  | 'not applied'
  | 'not re-applied'
  | 'not sent'
  | 'blocked'
  | 'unconfirmed'
  | 'lost'
  | 'interrupted'

export interface LostCommitPlan {
  readonly sent: boolean
  readonly resend: boolean
}

export const STATUS_POLLS = 20
export const STATUS_POLL_MS = 250

export async function settleLostCommit(ports: LostCommitPorts, plan: LostCommitPlan = { sent: true, resend: true }): Promise<LostCommitOutcome> {
  if (!plan.sent) return 'not sent'
  let status: RequestStatus
  for (let poll = 0; ; poll += 1) {
    try {
      status = await ports.status()
    } catch (error) {
      return ports.exited?.(error) ? 'interrupted' : 'lost'
    }
    if (status !== 'in_progress') break
    if (poll >= STATUS_POLLS) return 'unconfirmed'
    await ports.wait(STATUS_POLL_MS)
  }
  if (status === 'committed') return 'kept'
  // The worker could not settle its own write: whether the edit is in the image is not known, and sending it
  // again could apply it twice.
  if (status === 'uncertain') return 'unconfirmed'
  if (status !== 'unknown') return 'not applied'
  if (!plan.resend) return 'not re-applied'
  try {
    return (await ports.retry()) === 'applied' ? 'applied again' : 'not applied'
  } catch (error) {
    return ports.exited?.(error) ? 'interrupted' : 'lost'
  }
}

export function leaseBacked(operations: readonly { readonly args?: unknown }[]): boolean {
  const seen = (value: unknown, depth: number): boolean => {
    if (depth > 8 || value === null || typeof value !== 'object') return false
    if (Array.isArray(value)) return value.some((v) => seen(v, depth + 1))
    return Object.entries(value).some(([key, v]) => key === 'asset_id' || seen(v, depth + 1))
  }
  return operations.some((o) => seen(o.args, 0))
}

export interface SettledLine {
  readonly label: string
  readonly outcome: LostCommitOutcome
}

const OUTCOME_TEXT: Readonly<Record<LostCommitOutcome, (label: string) => string>> = {
  kept: (l) => `“${l}” was kept`,
  'applied again': (l) => `“${l}” was applied again`,
  'applied after restart': (l) => `“${l}”, which was waiting, was applied after the restart`,
  'not applied': (l) => `“${l}” was not applied`,
  'not re-applied': (l) => `“${l}” was not applied again because the file it used is no longer available; do it again`,
  'not sent': (l) => `“${l}” was waiting and was not applied; do it again`,
  blocked: (l) => `“${l}” was waiting behind an edit that is not in the image, so it was not applied; do it again`,
  unconfirmed: (l) => `“${l}” could not be confirmed; check the image before going on`,
  lost: (l) => `“${l}” may not have been applied; check the image before going on`,
  interrupted: (l) => `“${l}” is settled after the next restart`,
}

export function settledText(lines: readonly SettledLine[]): string {
  return lines.map((l) => OUTCOME_TEXT[l.outcome](l.label)).join('; ')
}
