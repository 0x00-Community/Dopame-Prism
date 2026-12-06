export interface PrecisionPathDecl {
  readonly depth: number
  readonly when: string
  readonly selectable: boolean
  readonly storage: string
  readonly input: string
  readonly compute: string
  readonly intermediate: string
  readonly output: string
  readonly low: string
  readonly bound: string
  readonly loss: string
  readonly verified_by: string
}

export interface OpPrecisionDecl {
  readonly op: string
  readonly writes: 'pixels' | 'masks' | 'nothing'
  readonly paths: readonly PrecisionPathDecl[]
}

export const BEGIN = '<!-- precision-matrix:begin -->'
export const END = '<!-- precision-matrix:end -->'

const BITS: Readonly<Record<string, string>> = {
  none: '无',
  u8: 'UInt8',
  high8: 'UInt8（高字节）',
  u8x257: 'UInt8 × 257',
  u16: 'UInt16',
  f32: 'Float32',
  copy: '搬运',
  vector: '矢量',
}

const LOW: Readonly<Record<string, string>> = {
  none: '不适用',
  moved: '搬运',
  computed: '重算',
  from_high: '逐样本 `lo := hi`',
  rebuilt: '整层 `lo := hi`',
  fresh: '新图层 `lo := hi`',
  dropped: '丢弃',
}

const WHEN: Readonly<Record<string, string>> = {
  '': '默认',
  'locked transparency': '锁定透明像素',
  'arbitrary angle': '任意角度',
  'gradient map': '渐变映射',
  'color balance': '色彩平衡',
  'photo filter': '照片滤镜',
  'replace color': '替换颜色',
  posterize: '色调分离',
  threshold: '阈值',
  'curves from points': '曲线，带控制点',
  'curves from a table': '曲线，只有查找表',
  'gaussian or box blur': '高斯或方框模糊',
  'to 8 bits': '转为 8 位',
  'to 16 bits': '转为 16 位',
  '16-bit payload': '16 位载荷',
  'the lower layer has a style': '下层带样式',
}

function label(map: Readonly<Record<string, string>>, key: string): string {
  return map[key] ?? key
}

function bound(text: string): string {
  if (text === '') return '未测'
  if (text.startsWith('derived ')) return `推导 ${text.slice(8)}`
  if (text.startsWith('measured ')) return `实测 ${text.slice(9)}`
  return text
}

function loss(p: PrecisionPathDecl): string {
  if (p.loss !== '') return p.loss
  return p.low === 'dropped' ? '用户选择的降位' : '无损失'
}

function when(p: PrecisionPathDecl): string {
  const name = label(WHEN, p.when)
  return p.selectable ? name : `${name}（由文档状态决定）`
}

function depth(p: PrecisionPathDecl): string {
  return p.depth === 0 ? '8 与 16' : String(p.depth)
}

function shown(p: PrecisionPathDecl): boolean {
  return p.depth !== 8 || p.when !== ''
}

function lossy(p: PrecisionPathDecl): boolean {
  return p.depth !== 8 && p.loss !== ''
}

export function renderPrecisionMatrix(ops: readonly OpPrecisionDecl[]): string {
  const pixels = ops.filter((o) => o.writes === 'pixels')
  const masks = ops.filter((o) => o.writes === 'masks')
  const nothing = ops.filter((o) => o.writes === 'nothing')
  const rows = [...pixels, ...masks].flatMap((o) => o.paths.filter(shown).map((p) => ({ op: o.op, p })))
  const declared = rows.filter((r) => lossy(r.p)).length
  const lines = [
    BEGIN,
    '',
    `op 表登记 ${ops.length} 个 op：写图层像素的 ${pixels.length} 个，只写 8 位蒙版、通道或选区的 ${masks.length} 个，不写像素的 ${nothing.length} 个。下表每行是一条 16 位文档里的路径（8 位文档只列有条件的路径），共 ${rows.length} 行，其中 ${declared} 行声明了损失，没有未声明的行。`,
    '',
    '| op | 位深 | 条件 | 存储 | 输入 | 计算 | 中间 | 输出 | 低字节 | 误差上界 | 声明的损失 | 验证 |',
    '|---|---|---|---|---|---|---|---|---|---|---|---|',
    ...rows.map(({ op, p }) =>
      [
        `\`${op}\``,
        depth(p),
        when(p),
        label(BITS, p.storage),
        label(BITS, p.input),
        label(BITS, p.compute),
        label(BITS, p.intermediate),
        label(BITS, p.output),
        label(LOW, p.low),
        bound(p.bound),
        loss(p),
        p.verified_by === '' ? '无' : `\`${p.verified_by}\``,
      ].join(' | '),
    ).map((row) => `| ${row} |`),
    '',
    `不写像素的 op：${nothing.map((o) => `\`${o.op}\``).join('、')}。`,
    '',
    END,
  ]
  return lines.join('\n')
}

export function replaceMatrix(doc: string, matrix: string): string | null {
  const begin = doc.indexOf(BEGIN)
  const end = doc.indexOf(END)
  if (begin < 0 || end < begin) return null
  return doc.slice(0, begin) + matrix + doc.slice(end + END.length)
}
