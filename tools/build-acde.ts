import { spawnSync } from 'node:child_process'
import { chmodSync, copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const BACKEND = 'apps/editor-backend'
const ENTRY = `${BACKEND}/acde/server.ts`
const MANIFEST_KEYS = ['label', 'icon', 'capabilities', 'optional', 'services', 'requests', 'schemes', 'heapMb', 'size'] as const

function usage(): never {
  console.error('usage: bun tools/build-acde.ts [--out dir] [--id app-id] [--acdev path] [--no-check]')
  console.error('Bundles the page, stages the acde backend and the worker, then runs acdev 2.0 build (and check) into <out>/package.')
  process.exit(2)
}

interface Options {
  out: string
  id: string | null
  acdev: string
  check: boolean
}

function options(argv: readonly string[]): Options {
  const opts: Options = { out: join(ROOT, 'dist', 'acde'), id: null, acdev: process.env.ACDEV2 ?? join(ROOT, '..', 'build', 'acdev2'), check: true }
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i]
    const value = (): string => argv[++i] ?? usage()
    if (arg === '--out') opts.out = resolve(value())
    else if (arg === '--id') opts.id = value()
    else if (arg === '--acdev') opts.acdev = resolve(value())
    else if (arg === '--no-check') opts.check = false
    else usage()
  }
  return opts
}

function readJsonc(file: string): Record<string, unknown> {
  const text = readFileSync(file, 'utf8')
  const plain = text.replace(/"(?:\\.|[^"\\])*"|\/\/[^\n]*|\/\*[\s\S]*?\*\//g, (token) => (token.startsWith('/') ? '' : token))
  return JSON.parse(plain.replace(/,(\s*[}\]])/g, '$1')) as Record<string, unknown>
}

function platform(): string {
  return `${process.platform}-${process.arch}`
}

function manifest(config: Record<string, unknown>, id: string | null, worker: string): Record<string, unknown> {
  const out: Record<string, unknown> = { type: 'app', id: id ?? config.id, entry: 'index.html' }
  for (const key of MANIFEST_KEYS) if (config[key] !== undefined) out[key] = config[key]
  out.backend = { entry: ENTRY, files: [worker] }
  return out
}

interface BunBuild {
  build(options: Record<string, unknown>): Promise<{ readonly success: boolean; readonly logs: readonly unknown[] }>
}

async function bundlePage(web: string): Promise<void> {
  const bun = (globalThis as { Bun?: BunBuild }).Bun
  if (!bun) throw new Error('the page bundle needs Bun (bun tools/build-acde.ts)')
  const result = await bun.build({
    entrypoints: [join(ROOT, 'apps', 'editor-ui', 'index.html')],
    outdir: web,
    target: 'browser',
    format: 'esm',
    minify: true,
    sourcemap: 'none',
    splitting: true,
    define: { 'process.env.NODE_ENV': '"production"' },
    throw: false,
  })
  if (!result.success) {
    for (const log of result.logs) console.error(log)
    throw new Error('page bundle failed')
  }
}

function stageBackend(stage: string): void {
  for (const dir of ['core', 'acde']) {
    const from = join(ROOT, BACKEND, dir)
    const to = join(stage, BACKEND, dir)
    mkdirSync(to, { recursive: true })
    for (const name of readdirSync(from)) {
      if (name.endsWith('.ts') && !name.endsWith('.test.ts')) copyFileSync(join(from, name), join(to, name))
    }
  }
}

function stageWorker(stage: string): string {
  const name = process.platform === 'win32' ? 'editor-worker.exe' : 'editor-worker'
  const built = [join(ROOT, 'public', 'bin', platform(), name), join(ROOT, 'native', 'build', name)].find((file) => existsSync(file))
  if (!built) throw new Error(`no built worker for ${platform()}: run tools/build-native.sh`)
  const rel = `workers/${platform()}/${name}`
  mkdirSync(join(stage, dirname(rel)), { recursive: true })
  copyFileSync(built, join(stage, rel))
  chmodSync(join(stage, rel), 0o755)
  return rel
}

function acdev(path: string, ...args: string[]): void {
  const run = spawnSync(path, args, { stdio: 'inherit' })
  if (run.error) throw new Error(`${path}: ${run.error.message} (set ACDEV2 or --acdev to the acdev 2.0 CLI)`)
  if (run.status !== 0) throw new Error(`acdev ${args[0]} failed with status ${run.status}`)
}

async function main(): Promise<void> {
  const opts = options(process.argv.slice(2))
  const stage = join(opts.out, 'stage')
  const pkg = join(opts.out, 'package')
  rmSync(stage, { recursive: true, force: true })
  mkdirSync(stage, { recursive: true })
  await bundlePage(join(stage, 'web'))
  stageBackend(stage)
  const worker = stageWorker(stage)
  const config = manifest(readJsonc(join(ROOT, 'acde.config.jsonc')), opts.id, worker)
  writeFileSync(join(stage, 'acde.config.jsonc'), `${JSON.stringify(config, null, 2)}\n`)
  acdev(opts.acdev, 'build', stage, '--web-root', 'web', '--out', pkg)
  if (opts.check) acdev(opts.acdev, 'check', pkg)
  console.log(`[build-acde] ${config.id as string}: ACDE_PATH=${pkg} acde app ${config.id as string}`)
}

await main()
