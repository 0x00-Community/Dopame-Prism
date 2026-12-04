import { spawn } from 'node:child_process'
import { createHash } from 'node:crypto'
import { existsSync, mkdtempSync, rmSync } from 'node:fs'
import { loadavg, tmpdir } from 'node:os'
import { join } from 'node:path'
import { createBackend } from '../apps/editor-backend/core/backend.ts'
import { decodeHttpBody, encodeHttpBody, MAX_HTTP_BODY } from '../apps/editor-backend/core/frames.ts'
import { bunHost } from '../apps/editor-backend/worker.ts'

interface BunServe {
  serve(options: { unix: string; fetch(request: Request): Promise<Response> }): unknown
}

type Json = Record<string, unknown>

const MiB = 1024 * 1024

function flag(name: string, fallback: number): number {
  const at = process.argv.indexOf(`--${name}`)
  return at > 0 ? Number(process.argv[at + 1]) : fallback
}

function option(name: string): string | undefined {
  const at = process.argv.indexOf(`--${name}`)
  return at > 0 ? process.argv[at + 1] : undefined
}

function serve(socket: string): void {
  const bun = (globalThis as { Bun?: BunServe }).Bun
  if (!bun) throw new Error('bench-backend serve runs on Bun')
  const backend = createBackend(bunHost())
  bun.serve({ unix: socket, fetch: (request) => backend.fetch(request) })
  const stop = (): void => void backend.shutdown().then(() => process.exit(0))
  process.on('SIGINT', stop)
  process.on('SIGTERM', stop)
  console.log('ready')
}

async function rpc(socket: string, json: Json, bin?: Uint8Array): Promise<{ result: Json; bin: Uint8Array; ms: number; headers: Headers }> {
  const t0 = performance.now()
  const response = await fetch('http://localhost/rpc', { method: 'POST', body: encodeHttpBody(json, bin), unix: socket } as RequestInit)
  const body = new Uint8Array(await response.arrayBuffer())
  const ms = performance.now() - t0
  const reply = decodeHttpBody(body)
  if (reply.json.ok !== true) throw new Error(`${String(json.method)}: ${JSON.stringify(reply.json.error)}`)
  return { result: reply.json.result as Json, bin: reply.bin, ms, headers: response.headers }
}

function median(values: readonly number[]): number {
  const sorted = [...values].sort((a, b) => a - b)
  return sorted[Math.floor(sorted.length / 2)]!
}

function pattern(bytes: number): Uint8Array {
  const out = new Uint8Array(bytes)
  let x = 0x9e3779b9
  for (let i = 0; i < bytes; i += 4) {
    x ^= x << 13
    x ^= x >>> 17
    x ^= x << 5
    out[i] = x & 0xff
    out[i + 1] = (x >>> 8) & 0xff
    out[i + 2] = (x >>> 16) & 0xff
    out[i + 3] = 255
  }
  return out
}

function sha(bytes: Uint8Array): string {
  return createHash('sha256').update(bytes).digest('hex').slice(0, 16)
}

function row(label: string, runs: readonly { ms: number; headers: Headers }[], bytes: number): void {
  const ms = median(runs.map((r) => r.ms))
  const backend = median(runs.map((r) => Number(r.headers.get('x-backend-ms') ?? NaN)))
  const read = median(runs.map((r) => Number(r.headers.get('x-backend-read-ms') ?? NaN)))
  const worker = median(runs.map((r) => Number(r.headers.get('x-backend-worker-ms') ?? NaN)))
  const min = Math.min(...runs.map((r) => r.ms))
  const rate = bytes / MiB / (ms / 1000)
  console.log(`${label}: n ${runs.length} median ${ms.toFixed(1)} ms min ${min.toFixed(1)} ms ${rate.toFixed(0)} MiB/s backend ${backend.toFixed(1)} ms (body ${read.toFixed(1)}, worker ${worker.toFixed(1)}, reply ${(backend - read - worker).toFixed(1)})`)
}

async function bench(): Promise<void> {
  const side = flag('side', 4096)
  const count = flag('count', 20)
  const readCount = flag('reads', count)
  const dir = mkdtempSync(join(tmpdir(), 'bench-backend-'))
  const socket = join(dir, 'backend.sock')
  const profile = option('cpu-prof')
  const prof = profile ? ['--cpu-prof', `--cpu-prof-dir=${profile}`] : []
  const server = spawn('/usr/bin/time', ['-l', process.execPath, ...prof, import.meta.filename, 'serve', socket], {
    env: { ...process.env, ACDE_APP_DATA: join(dir, 'data') },
    stdio: ['ignore', 'inherit', 'pipe'],
  })
  let usage = ''
  server.stderr!.on('data', (chunk: Buffer) => (usage += chunk.toString()))
  const done = new Promise<void>((resolve) => server.on('exit', () => resolve()))
  try {
    for (let i = 0; !existsSync(socket); i++) {
      if (i > 200) throw new Error('backend did not listen')
      await new Promise((resolve) => setTimeout(resolve, 25))
    }
    const bytes = side * side * 4
    const rows = Math.min(side, Math.floor((MAX_HTTP_BODY - 4096) / (side * 4)))
    const pixels = pattern(side * rows * 4)
    const created = await rpc(socket, { method: 'document.create', payload: { name: 'Bench', width: side, height: side, background: 'transparent' } })
    const doc = created.result.document_id as string
    let revision = created.result.revision as number
    const rect = { x: 0, y: 0, w: side, h: side }
    const paste = { x: 0, y: 0, w: side, h: rows }
    const commit = (): Promise<Awaited<ReturnType<typeof rpc>>> =>
      rpc(socket, {
        method: 'edit.commit',
        payload: {
          document_id: doc,
          transaction: {
            schema_version: '1.0',
            transaction_id: `w${revision}`,
            document_id: doc,
            expected_revision: revision,
            label: 'bench',
            operations: [{ op: 'pixels.paste', target_id: '', args: { rect: paste, name: 'Pixels' } }],
          },
        },
      }, pixels)
    const writes = []
    for (let i = 0; i < count; i++) {
      const written = await commit()
      writes.push(written)
      revision = (written.result.snapshot as Json).revision as number
      if (i + 1 < count) {
        const undone = await rpc(socket, { method: 'edit.undo', payload: { document_id: doc, expected_revision: revision } })
        revision = (undone.result.snapshot as Json).revision as number
      }
    }
    const nodes = (writes.at(-1)!.result.snapshot as Json).nodes as Json[]
    const layer = nodes.find((n) => n.name === 'Pixels')!.id as string
    const reads = []
    for (let i = 0; i < readCount; i++) {
      const read = await rpc(socket, { method: 'layer.read', payload: { document_id: doc, layer_id: layer, rect } })
      if (read.bin.byteLength !== bytes) throw new Error(`layer.read returned ${read.bin.byteLength} bytes`)
      if (i === 0 && sha(read.bin.subarray(0, pixels.byteLength)) !== sha(pixels)) throw new Error('layer.read bytes differ from the written pixels')
      reads.push(read)
    }
    console.log(`side ${side} read ${bytes} B write ${pixels.byteLength} B load ${loadavg().map((l) => l.toFixed(2)).join(' ')} pixels ${sha(pixels)}`)
    row('layer.read', reads, bytes)
    row('edit.commit pixels.paste', writes, pixels.byteLength)
  } finally {
    server.kill('SIGINT')
    await done
    rmSync(dir, { recursive: true, force: true })
  }
  for (const key of ['maximum resident set size', 'instructions retired', 'peak memory footprint']) {
    const hit = usage.split('\n').find((line) => line.includes(key))
    if (hit) console.log(`backend ${key}: ${Number(hit.trim().split(/\s+/)[0]).toLocaleString('en-US')}`)
  }
}

if (process.argv[2] === 'serve') serve(process.argv[3]!)
else await bench()
