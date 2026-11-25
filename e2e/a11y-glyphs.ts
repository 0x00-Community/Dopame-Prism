import { spawnSync } from 'node:child_process'

const cli = process.env.ACDEV_CLI ?? '/Users/guzhengcheng/work_space/dopame/build/acdev-next'
const session = process.env.ACDEV_SESSION ? ['--session', process.env.ACDEV_SESSION] : []
const out = spawnSync(cli, ['inspect', ...session], { encoding: 'utf8' }).stdout ?? ''
const named = out.split('\n').filter((l) => /^\s*- [a-z]+ "/.test(l))
const glyphs = named.filter((l) => /[-]/.test(l))
console.log(`${named.length} named nodes, ${glyphs.length} with icon glyphs in the name`)
for (const l of glyphs.slice(0, 8)) console.log(`  ${l.trim().replace(/[-]/g, '<glyph>')}`)
