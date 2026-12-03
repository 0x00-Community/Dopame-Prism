import { createBackend } from './core/backend.ts'
import { legacyStorage, moveLegacyData } from './legacy.ts'
import { bunHost } from './worker.ts'

const host = bunHost()
try {
  const moved = moveLegacyData(host.dataDir, process.env.ACDE_APP_ID)
  if (moved) console.log(`[editor-backend] data of the old app id: ${moved}`)
} catch (error) {
  console.log(`[editor-backend] data of the old app id not moved: ${String(error)}`)
}
const backend = createBackend(host)

export default {
  async fetch(request: Request): Promise<Response> {
    if (new URL(request.url).pathname === '/legacy-storage') {
      return Response.json({ items: await legacyStorage(host.dataDir, process.env.ACDE_APP_ID).catch(() => ({})) })
    }
    return backend.fetch(request)
  },
}

function shutdown(): void {
  setTimeout(() => process.exit(0), 3000).unref()
  void backend.shutdown().then(() => process.exit(0))
}

process.on('SIGTERM', shutdown)
process.on('SIGINT', shutdown)
