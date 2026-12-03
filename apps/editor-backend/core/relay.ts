export function relayReply(request: Record<string, unknown>, reply: Record<string, unknown>): Record<string, unknown> {
  return { ...reply, request_id: request.request_id ?? null }
}
