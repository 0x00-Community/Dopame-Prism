import { PAGE_APPROVAL, stampApproval } from './approval.ts'
import { decodeHttpBody, encodeHttpBody, MAX_HTTP_BODY } from './frames.ts'
import type { Backend, BackendHost } from './host.ts'
import { relayReply } from './relay.ts'
import { WorkerSupervisor } from './supervisor.ts'

const FRAME_TYPE = 'application/x-dopame-frame'

function errorFrame(code: string, message: string, status: number, traceId?: unknown): Response {
  const body = encodeHttpBody({ protocol_version: '1.0', ok: false, trace_id: traceId, error: { code, message, retryable: code === 'INTERNAL_ERROR' } })
  return new Response(body, { status, headers: { 'content-type': FRAME_TYPE } })
}

function agentGateway(): Response {
  return Response.json(
    {
      ok: false,
      code: 'UNSUPPORTED',
      message: 'The agent gateway (SPEC-09, contracts AgentEditingGateway) is not enabled: the Dopame OS agent interface is not exposed to third-party apps yet.',
    },
    { status: 501 },
  )
}

export function createBackend(host: BackendHost): Backend {
  const worker = new WorkerSupervisor(host)
  const session = `s${host.pid}-${Date.now().toString(36)}`

  async function rpc(request: Request): Promise<Response> {
    const t0 = performance.now()
    const length = Number(request.headers.get('content-length') ?? 0)
    if (length > MAX_HTTP_BODY) return errorFrame('OUT_OF_BUDGET', `request body ${length} exceeds ${MAX_HTTP_BODY}`, 413)
    let json: Record<string, unknown>
    let bin: Uint8Array
    try {
      const body = new Uint8Array(await request.arrayBuffer())
      if (body.byteLength > MAX_HTTP_BODY) return errorFrame('OUT_OF_BUDGET', `request body ${body.byteLength} exceeds ${MAX_HTTP_BODY}`, 413)
      ;({ json, bin } = decodeHttpBody(body))
    } catch (error) {
      return errorFrame('INVALID_ARGUMENT', String(error), 400)
    }
    const t1 = performance.now()
    try {
      const reply = await worker.call({ ...stampApproval(json, PAGE_APPROVAL), protocol_version: json.protocol_version ?? '1.0', session_id: session }, bin)
      const t2 = performance.now()
      const body = encodeHttpBody(relayReply(json, reply.json), reply.bin, reply.room)
      return new Response(body, {
        headers: {
          'content-type': FRAME_TYPE,
          'x-backend-read-ms': (t1 - t0).toFixed(3),
          'x-backend-worker-ms': (t2 - t1).toFixed(3),
          'x-backend-ms': (performance.now() - t0).toFixed(3),
        },
      })
    } catch (error) {
      return errorFrame('INTERNAL_ERROR', String(error), 503, json.trace_id)
    }
  }

  function health(): Response {
    return Response.json({
      runtime: host.runtime,
      session,
      pid: host.pid,
      worker: { state: worker.state, pid: worker.pid, binary: worker.binary, handshake: worker.handshake, lastExit: worker.lastExit, dataDir: worker.dataDir },
    })
  }

  return {
    async fetch(request: Request): Promise<Response> {
      const path = new URL(request.url).pathname
      if (path === '/rpc' && request.method === 'POST') return rpc(request)
      if (path === '/health') {
        await worker.ensure().catch(() => undefined)
        return health()
      }
      if (path.startsWith('/agent/')) return agentGateway()
      return new Response('not found', { status: 404 })
    },
    shutdown: () => worker.stop(),
  }
}
