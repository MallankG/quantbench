import { execFileSync } from 'node:child_process'
import { readdirSync, readFileSync } from 'node:fs'
import { expect, it } from 'vitest'

it('has a current copy of the results', () => {
  expect(execFileSync('node', ['scripts/sync-results.mjs', '--check'], { encoding: 'utf8' })).toContain('up to date')
})

it('never uses the mock or the fake results on the site', () => {
  const files = (readdirSync('src', { recursive: true }) as string[]).filter((f) => /\.tsx?$/.test(f))
  for (const f of files) expect(readFileSync(`src/${f}`, 'utf8'), f).not.toMatch(/tests\/|fixtures|mock/)
})

it('has a strict security policy, and no inline script', () => {
  const { services } = JSON.parse(readFileSync('../vercel.json', 'utf8'))
  const policy: string = services.web.headers[0].headers.find((h: { key: string }) => h.key === 'Content-Security-Policy').value
  expect(policy).not.toMatch(/unsafe|\*|https?:/)
  expect(readFileSync('index.html', 'utf8')).not.toMatch(/<script(?![^>]*src=)|<style| on\w+=/)
})

// WCAG contrast of the colours in styles.css.
function light([r, g, b]: number[]) {
  const f = (v: number) => (v / 255 <= 0.03928 ? v / 255 / 12.92 : ((v / 255 + 0.055) / 1.055) ** 2.4)
  return 0.2126 * f(r) + 0.7152 * f(g) + 0.0722 * f(b)
}
const rgb = (hex: string) => [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16))
function contrast(a: string, b: string) {
  const [x, y] = [light(rgb(a)), light(rgb(b))].sort((m, n) => n - m)
  return (x + 0.05) / (y + 0.05)
}
const css = readFileSync('src/styles.css', 'utf8')
const theme = (selector: string) => Object.fromEntries([...css.slice(css.indexOf(`${selector} {`)).split('}')[0].matchAll(/--([\w-]+): (#[0-9a-f]{6});/g)].map((m) => [m[1], m[2]]))

it.each([':root', '.dark'])('has enough contrast in %s', (selector) => {
  const c = theme(selector)
  const surfaces = ['background', 'card', 'well', 'popover']
  for (const text of ['foreground', 'muted-foreground', 'primary', 'good', 'miss', 'signal-text', 'buy-text', 'sell-text'])
    for (const s of surfaces) expect(contrast(c[text], c[s]), `${text} on ${s}`).toBeGreaterThanOrEqual(4.5)
  for (const [text, s] of [['primary-foreground', 'primary'], ['signal-ink', 'signal'], ['foreground', 'accent'], ['muted-foreground', 'accent'], ['muted-foreground', 'muted'], ['foreground', 'secondary'], ['card', 'good'], ['card', 'miss']])
    expect(contrast(c[text], c[s]), `${text} on ${s}`).toBeGreaterThanOrEqual(4.5)
  for (const edge of ['input', 'ring', 's1', 's2', 's3', 'buy', 'sell']) expect(contrast(c[edge], c.card), `${edge} on card`).toBeGreaterThanOrEqual(3)
})
