// Copies ../results/*.json and ../results/charts/*.json into src/data/results.json,
// because the host builds this folder alone. With --check it only compares.
import { existsSync, readdirSync, readFileSync, writeFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { join } from 'node:path'

const from = fileURLToPath(new URL('../../results/', import.meta.url))
const to = fileURLToPath(new URL('../src/data/results.json', import.meta.url))

const files = (folder) => (existsSync(folder) ? readdirSync(folder).filter((f) => f.endsWith('.json')).sort().map((f) => join(folder, f)) : [])
const read = (file) => {
  const found = JSON.parse(readFileSync(file, 'utf8'))
  return Array.isArray(found) ? found : [found]
}

const drawable = (c) => c.id && c.suite && c.title && c.x?.label && Array.isArray(c.series) && c.series.length > 0
  && (c.kind === 'dots' ? c.rows?.length > 0 && c.series.every((s) => s.name && s.values?.length === c.rows.length) : c.y?.label && c.series.every((s) => s.name && s.points?.length > 0))

export function collect(folder = from) {
  const results = files(folder).flatMap(read)
  const curves = files(join(folder, 'charts')).flatMap((file) => {
    const found = read(file)
    const good = found.filter(drawable)
    if (good.length < found.length) console.warn(`${file}: in another shape than docs/CONTRACTS.md describes, so the site does not draw it`)
    return good
  })
  return `${JSON.stringify({ results, curves }, null, 1)}\n`
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  if (!existsSync(join(from, '..', 'docs'))) {
    console.log('The results folder is not here (this folder is built alone): using the copy.')
  } else {
    const fresh = collect()
    if (process.argv.includes('--check')) {
      if (!existsSync(to) || readFileSync(to, 'utf8') !== fresh) {
        console.error('src/data/results.json is out of date: run "npm run sync-results" and commit it.')
        process.exit(1)
      }
      console.log('The copy of the results is up to date.')
    } else {
      writeFileSync(to, fresh)
      console.log(`Copied ${JSON.parse(fresh).results.length} results and ${JSON.parse(fresh).curves.length} curves.`)
    }
  }
}
