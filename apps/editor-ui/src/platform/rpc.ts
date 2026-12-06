import { perf } from './perf.ts'

export class RpcError extends Error {
  readonly code: string
  readonly retryable: boolean
  readonly reason: string
  readonly details: Readonly<Record<string, unknown>> | null

  constructor(code: string, message: string, retryable = false, details: Readonly<Record<string, unknown>> | null = null) {
    super(`${code}: ${message}`)
    this.code = code
    this.retryable = retryable
    this.reason = message
    this.details = details
  }
}

export interface RpcReply<T> {
  readonly result: T
  readonly bin: Uint8Array
  readonly totalMs: number
  readonly workerMs: number
  readonly backendMs: number
}

export interface CallOptions {
  readonly bin?: Uint8Array
  readonly idempotencyKey?: string
  readonly traceId?: string
  readonly deadlineMs?: number
}

export function workerExited(error: unknown): boolean {
  return error instanceof RpcError && /worker exited/.test(error.reason)
}

let workerLost: () => void = () => {}
let documentOpen: (id: string) => boolean = () => true

export function onWorkerLost(handler: () => void): void {
  workerLost = handler
}

export function onDocumentCheck(check: (id: string) => boolean): void {
  documentOpen = check
}

const encoder = new TextEncoder()
const decoder = new TextDecoder()
let sequence = 0

export function newId(prefix: string): string {
  const random = crypto.getRandomValues(new Uint32Array(2))
  return `${prefix}-${Date.now().toString(36)}-${random[0]!.toString(36)}${random[1]!.toString(36)}`
}

export async function call<T>(method: string, payload: Record<string, unknown>, options: CallOptions = {}): Promise<RpcReply<T>> {
  const traceId = options.traceId ?? newId('t')
  const envelope: Record<string, unknown> = { protocol_version: '1.0', request_id: `p${++sequence}`, method, trace_id: traceId, payload }
  if (options.idempotencyKey) envelope.idempotency_key = options.idempotencyKey
  if (options.deadlineMs) envelope.deadline_ms = options.deadlineMs
  const json = encoder.encode(JSON.stringify(envelope))
  const binLength = options.bin?.byteLength ?? 0
  const body = new Uint8Array(4 + json.byteLength + binLength)
  new DataView(body.buffer).setUint32(0, json.byteLength, true)
  body.set(json, 4)
  if (options.bin) body.set(options.bin, 4 + json.byteLength)
  const t0 = performance.now()
  const response = await fetch('/rpc', { method: 'POST', body, headers: { 'content-type': 'application/x-dopame-frame' } })
  const buffer = new Uint8Array(await response.arrayBuffer())
  const totalMs = performance.now() - t0
  if (buffer.byteLength < 4) throw new RpcError('INTERNAL_ERROR', `backend answered ${response.status} without a frame`)
  const jsonLength = new DataView(buffer.buffer, buffer.byteOffset, buffer.byteLength).getUint32(0, true)
  const reply = JSON.parse(decoder.decode(buffer.subarray(4, 4 + jsonLength))) as {
    ok: boolean
    result?: T
    error?: { code: string; message: string; retryable?: boolean; details?: Record<string, unknown> }
    worker_ms?: number
  }
  const backendMs = Number(response.headers.get('x-backend-ms') ?? 0)
  const workerMs = reply.worker_ms ?? 0
  perf.span('rpc', method, totalMs, { traceId, workerMs, backendMs, bytesIn: body.byteLength, bytesOut: buffer.byteLength })
  if (!reply.ok) {
    const message = reply.error?.message ?? 'unknown error'
    const missing = reply.error?.code === 'NOT_FOUND' ? /^document (\S+) not found$/.exec(message) : null
    if (/worker exited/.test(message) || (missing && documentOpen(missing[1]!))) workerLost()
    throw new RpcError(reply.error?.code ?? 'INTERNAL_ERROR', message, reply.error?.retryable, reply.error?.details ?? null)
  }
  return { result: reply.result as T, bin: buffer.subarray(4 + jsonLength), totalMs, workerMs, backendMs }
}
