export type Origin = 'human' | 'agent'

export interface Approval {
  readonly origin: Origin
  readonly policy: { readonly principal: string; readonly scopes: readonly string[]; readonly approved: boolean }
}

export const STAMPED_METHODS: ReadonlySet<string> = new Set(['edit.commit', 'edit.validate'])

export const PAGE_APPROVAL: Approval = {
  origin: 'human',
  policy: { principal: 'user', scopes: ['document:write'], approved: true },
}

function isObject(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value)
}

export function stampApproval(request: Record<string, unknown>, approval: Approval): Record<string, unknown> {
  if (typeof request.method !== 'string' || !STAMPED_METHODS.has(request.method)) return request
  const payload = request.payload
  if (!isObject(payload) || !isObject(payload.transaction)) return request
  const rest = Object.fromEntries(Object.entries(payload.transaction).filter(([key]) => key !== 'origin' && key !== 'policy'))
  const transaction = { ...rest, origin: approval.origin, policy: { ...approval.policy, scopes: [...approval.policy.scopes] } }
  return { ...request, payload: { ...payload, transaction } }
}
