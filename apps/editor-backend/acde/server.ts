import { createBackend } from '../core/backend.ts'
import { acdeHost } from './host.ts'

const backend = createBackend(acdeHost())

export default {
  fetch: (request: Request): Promise<Response> => backend.fetch(request),
  shutdown: (): Promise<void> => backend.shutdown(),
}
