import { Acdev } from './lib/acdev.ts'

const out = new Acdev(process.env.ACDEV_SESSION ?? null).run('inspect').stdout ?? ''
const named = out.split('\n').filter((l) => /^\s*- [a-z]+ "/.test(l))
const glyphs = named.filter((l) => /[-]/.test(l))
console.log(`${named.length} named nodes, ${glyphs.length} with icon glyphs in the name`)
for (const l of glyphs.slice(0, 8)) console.log(`  ${l.trim().replace(/[-]/g, '<glyph>')}`)
