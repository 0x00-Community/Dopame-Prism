export interface CubeLut {
  readonly name: string
  readonly size: number
  readonly table: readonly number[]
  readonly min: readonly [number, number, number]
  readonly max: readonly [number, number, number]
}

export function parseCube(text: string, name: string): CubeLut {
  let size = 0
  let title = ''
  let min: [number, number, number] = [0, 0, 0]
  let max: [number, number, number] = [1, 1, 1]
  const table: number[] = []
  const triple = (parts: string[], line: number): [number, number, number] => {
    const v = parts.slice(0, 3).map(Number)
    if (v.length !== 3 || v.some((x) => !Number.isFinite(x))) throw new Error(`line ${line}: expected three numbers`)
    return [v[0]!, v[1]!, v[2]!]
  }
  text.split(/\r?\n/).forEach((raw, i) => {
    const line = raw.trim()
    if (!line || line.startsWith('#')) return
    const parts = line.split(/\s+/)
    const key = parts[0]!.toUpperCase()
    if (key === 'TITLE') title = line.slice(5).trim().replace(/^"|"$/g, '')
    else if (key === 'LUT_3D_SIZE') size = Number(parts[1])
    else if (key === 'LUT_1D_SIZE') throw new Error('1D LUTs are not supported')
    else if (key === 'DOMAIN_MIN') min = triple(parts.slice(1), i + 1)
    else if (key === 'DOMAIN_MAX') max = triple(parts.slice(1), i + 1)
    else if (/^[-+.\d]/.test(key)) table.push(...triple(parts, i + 1))
  })
  if (!Number.isInteger(size) || size < 2 || size > 65) throw new Error('LUT_3D_SIZE must be between 2 and 65')
  if (table.length !== size ** 3 * 3) throw new Error(`expected ${size ** 3} entries, found ${table.length / 3}`)
  return { name: title || name.replace(/\.cube$/i, ''), size, table, min, max }
}
