import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { createBackend } from './backend.ts'
import { decodeHttpBody, encodeFrame, encodeHttpBody, FrameDecoder } from './frames.ts'
import type { BackendHost, ChildExit, ChildOutput, NativeChild } from './host.ts'

type Json = Record<string, unknown>
type Answer = (request: Json, bin: Uint8Array) => { json: Json; bin?: Uint8Array } | null

interface FakeChild extends NativeChild {
  readonly requests: Json[]
  readonly killed: string[]
  stdinClosed: boolean
  exit(exit: ChildExit): void
}

function concat(parts: readonly Uint8Array[]): Uint8Array {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.byteLength, 0))
  let at = 0
  for (const part of parts) {
    out.set(part, at)
    at += part.byteLength
  }
  return out
}

function fakeChild(pid: number, output: ChildOutput, answer: Answer): FakeChild {
  const decoder = new FrameDecoder()
  let finish: (exit: ChildExit) => void = () => undefined
  const exited = new Promise<ChildExit>((resolve) => {
    finish = resolve
  })
  const child: FakeChild = {
    pid,
    exited,
    requests: [],
    killed: [],
    stdinClosed: false,
    write(bytes) {
      for (const frame of decoder.push(bytes)) {
        const request = frame.json as Json
        child.requests.push(request)
        const reply = answer(request, frame.bin)
        if (!reply) continue
        const wire = concat(encodeFrame({ ...reply.json, request_id: request.request_id }, reply.bin))
        setTimeout(() => {
          for (let at = 0; at < wire.byteLength; at += 7) output.stdout(wire.subarray(at, at + 7))
        }, 0)
      }
    },
    closeStdin() {
      child.stdinClosed = true
      setTimeout(() => finish({ code: 0, signal: null }), 0)
    },
    kill(signal) {
      child.killed.push(signal)
      setTimeout(() => finish({ code: null, signal }), 0)
    },
    exit: (exit) => finish(exit),
  }
  return child
}

const echo: Answer = (request, bin) => {
  if (request.method === 'session.handshake') return { json: { ok: true, result: { worker: 'fake' } } }
  return { json: { ok: true, result: { method: request.method, session: request.session_id, payload: request.payload } }, bin }
}

function fakeHost(answer: Answer = echo, worker: string | null = '/pkg/bin/editor-worker'): { host: BackendHost; children: FakeChild[] } {
  const children: FakeChild[] = []
  const host: BackendHost = {
    runtime: 'fake 1',
    pid: 4242,
    platform: 'test-arch',
    dataDir: '/data/dopame-prism',
    worker,
    spawn: async (binary, args, output) => {
      assert.equal(binary, worker)
      assert.deepEqual(args, ['--data-dir', '/data/dopame-prism'])
      const child = fakeChild(1000 + children.length, output, answer)
      children.push(child)
      return child
    },
  }
  return { host, children }
}

function rpcRequest(json: Json, bin?: Uint8Array): Request {
  return new Request('http://app/rpc', { method: 'POST', body: encodeHttpBody(json, bin) })
}

async function rpcReply(response: Response): Promise<{ json: Json; bin: Uint8Array }> {
  return decodeHttpBody(new Uint8Array(await response.arrayBuffer()))
}

describe('createBackend with a fake host', () => {
  test('relays a page request to the worker and its reply, bytes included, back to the page', async () => {
    const { host, children } = fakeHost()
    const backend = createBackend(host)
    const pixels = new Uint8Array([1, 2, 3, 250, 251])
    const response = await backend.fetch(rpcRequest({ request_id: 'p1', method: 'layer.read', payload: { layer_id: 'L1' } }, pixels))
    assert.equal(response.status, 200)
    assert.equal(response.headers.get('content-type'), 'application/x-dopame-frame')
    assert.ok(Number(response.headers.get('x-backend-ms')) >= 0)
    const reply = await rpcReply(response)
    assert.equal(reply.json.request_id, 'p1')
    const result = reply.json.result as Json
    assert.equal(result.method, 'layer.read')
    assert.deepEqual(result.payload, { layer_id: 'L1' })
    assert.match(String(result.session), /^s4242-[0-9a-z]+$/)
    assert.deepEqual([...reply.bin], [...pixels])
    assert.equal(children.length, 1)
    assert.deepEqual(children[0]!.requests.map((r) => [r.method, r.request_id]), [['session.handshake', 'b1'], ['layer.read', 'b2']])
  })

  test('reports the host and the worker on /health', async () => {
    const { host } = fakeHost()
    const backend = createBackend(host)
    const health = (await (await backend.fetch(new Request('http://app/health'))).json()) as Json
    assert.equal(health.runtime, 'fake 1')
    assert.equal(health.pid, 4242)
    const worker = health.worker as Json
    assert.equal(worker.state, 'ready')
    assert.equal(worker.pid, 1000)
    assert.equal(worker.binary, '/pkg/bin/editor-worker')
    assert.deepEqual(worker.handshake, { worker: 'fake' })
    assert.equal(worker.dataDir, '/data/dopame-prism')
  })

  test('fails the pending request when the worker dies and starts a new worker for the next one', async () => {
    const { host, children } = fakeHost((request, bin) => (request.method === 'filter.run' ? null : echo(request, bin)))
    const backend = createBackend(host)
    const pending = backend.fetch(rpcRequest({ request_id: 'p1', method: 'filter.run', trace_id: 't9' }))
    while (children[0]?.requests.length !== 2) await new Promise((resolve) => setTimeout(resolve, 1))
    children[0]!.exit({ code: null, signal: 'SIGKILL' })
    const failed = await pending
    assert.equal(failed.status, 503)
    const error = await rpcReply(failed)
    assert.equal(error.json.trace_id, 't9')
    assert.equal((error.json.error as Json).code, 'INTERNAL_ERROR')
    assert.match(String((error.json.error as Json).message), /worker exited \(code null, signal SIGKILL\)/)
    const health = (await (await backend.fetch(new Request('http://app/health'))).json()) as Json
    assert.equal((health.worker as Json).state, 'ready')
    const lastExit = (health.worker as Json).lastExit as Json
    assert.deepEqual([lastExit.code, lastExit.signal], [null, 'SIGKILL'])
    assert.equal(children.length, 2)
  })

  test('stops restarting after three starts within a minute', async () => {
    const { host, children } = fakeHost((request, bin) => (request.method === 'filter.run' ? null : echo(request, bin)))
    const backend = createBackend(host)
    for (let i = 0; i < 3; i++) {
      const pending = backend.fetch(rpcRequest({ request_id: `p${i}`, method: 'filter.run' }))
      while (children[i]?.requests.length !== 2) await new Promise((resolve) => setTimeout(resolve, 1))
      children[i]!.exit({ code: 134, signal: null })
      assert.equal((await pending).status, 503)
    }
    const refused = await rpcReply(await backend.fetch(rpcRequest({ request_id: 'p4', method: 'document.list' })))
    assert.match(String((refused.json.error as Json).message), /crashed 3 times within a minute/)
    assert.equal(children.length, 3)
  })

  test('answers missing when the package has no worker', async () => {
    const backend = createBackend(fakeHost(echo, null).host)
    const response = await backend.fetch(rpcRequest({ request_id: 'p1', method: 'document.list' }))
    assert.equal(response.status, 503)
    assert.match(String(((await rpcReply(response)).json.error as Json).message), /editor-worker for test-arch is not in the package/)
    const health = (await (await backend.fetch(new Request('http://app/health'))).json()) as Json
    assert.equal((health.worker as Json).state, 'missing')
  })

  test('refuses oversized bodies, unknown paths and the agent gateway without starting the worker', async () => {
    const { host, children } = fakeHost()
    const backend = createBackend(host)
    const big = new Request('http://app/rpc', { method: 'POST', headers: { 'content-length': String(64 * 1024 * 1024 + 1) }, body: new Uint8Array(4) })
    assert.equal((await backend.fetch(big)).status, 413)
    const unannounced = new Request('http://app/rpc', { method: 'POST', body: new Uint8Array(64 * 1024 * 1024 + 1) })
    unannounced.headers.delete('content-length')
    assert.equal(unannounced.headers.get('content-length'), null)
    assert.equal((await backend.fetch(unannounced)).status, 413)
    assert.equal((await backend.fetch(new Request('http://app/rpc', { method: 'POST', body: new Uint8Array(2) }))).status, 400)
    assert.equal((await backend.fetch(new Request('http://app/agent/edit'))).status, 501)
    assert.equal((await backend.fetch(new Request('http://app/nothing'))).status, 404)
    assert.equal(children.length, 0)
  })

  test('shutdown closes the worker stdin and waits for it to exit', async () => {
    const { host, children } = fakeHost()
    const backend = createBackend(host)
    await backend.fetch(new Request('http://app/health'))
    await backend.shutdown()
    assert.equal(children[0]!.stdinClosed, true)
    assert.deepEqual(children[0]!.killed, [])
    const health = (await (await backend.fetch(new Request('http://app/health'))).json()) as Json
    assert.equal((health.worker as Json).pid, 1001)
  })
})
