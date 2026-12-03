import { join } from 'node:path'

export function workerCandidates(here: string, cwd: string, platform: string, name: string): string[] {
  return [
    join(here, '../web/bin', platform, name),
    join(here, '../../../web/bin', platform, name),
    join(here, 'bin', platform, name),
    join(cwd, 'public/bin', platform, name),
    join(here, '../../../public/bin', platform, name),
  ]
}
