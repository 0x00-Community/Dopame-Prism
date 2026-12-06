export type RequestStatus = 'committed' | 'rejected' | 'unknown' | 'in_progress'

export interface LostCommitPorts {
  readonly status: () => Promise<RequestStatus>
  readonly retry: () => Promise<void>
}

export type LostCommitOutcome = 'kept' | 'applied again' | 'not applied' | 'lost'

export async function settleLostCommit(ports: LostCommitPorts): Promise<LostCommitOutcome> {
  let status: RequestStatus
  try {
    status = await ports.status()
  } catch {
    return 'lost'
  }
  if (status === 'committed') return 'kept'
  if (status !== 'unknown') return 'not applied'
  try {
    await ports.retry()
    return 'applied again'
  } catch {
    return 'lost'
  }
}
