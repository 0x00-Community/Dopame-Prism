import { protocolDrift } from '../model/ops.ts'
import { call } from '../platform/rpc.ts'
import { BLEND_INDEX } from '../model/types.ts'

export interface ProtocolCheck {
  readonly missing: readonly string[]
  readonly unknown: readonly string[]
  readonly blend: readonly string[]
}

export async function checkProtocol(): Promise<ProtocolCheck> {
  const reply = await call<{ ops: string[]; blend_modes: string[] }>('capabilities.list', {})
  const { missing, unknown } = protocolDrift(reply.result.ops)
  const blend = Object.entries(BLEND_INDEX)
    .filter(([name, index]) => reply.result.blend_modes[index] !== name)
    .map(([name, index]) => `${name}@${index}≠${reply.result.blend_modes[index] ?? '–'}`)
  return { missing, unknown, blend }
}
