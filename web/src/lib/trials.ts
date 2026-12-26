// The research assistant's log: one JSON line for each try. Every line holds the
// fingerprint of the line before it, so a changed line breaks the chain.
export interface Score { intervals: number; mean: number; sharpe: number; chance_above_zero: number; tries: number; best_sharpe_by_luck: number; chance_above_zero_after_tries: number }
export interface Trial {
  n: number; time: string; kind: 'backtest' | 'refused' | 'failed' | 'report'; market?: string
  versions?: { data: string; code: string; engine: string }
  settings?: Record<string, number | string>; days?: string; hypothesis?: string
  result?: { by_day: { day: string; profit_after_costs: number; profit_before_costs: number; fills: number; improvement: number }[]; profit: Score; improvement: Score }
  error?: { code: string; message: string }
  verdict?: string; text?: string
  previous: string
}
const START = '0'.repeat(64)

export async function fingerprint(line: string) {
  const hash = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(`${line}\n`))
  return [...new Uint8Array(hash)].map((b) => b.toString(16).padStart(2, '0')).join('')
}

// The number of the first line that does not fit the one before it, or null.
export async function firstBreak(lines: string[]): Promise<number | null> {
  let head = START
  for (const [i, line] of lines.entries()) {
    if ((JSON.parse(line) as Trial).previous !== head) return i + 1
    head = await fingerprint(line)
  }
  return null
}

// What somebody who wants a better looking log might do: turn one result around.
export function flatter(line: string) {
  const at = line.indexOf('"mean": ', line.indexOf('"improvement": {'))
  if (at < 0) return line
  const from = at + '"mean": '.length
  return line[from] === '-' ? line.slice(0, from) + line.slice(from + 1) : `${line.slice(0, from)}9${line.slice(from)}`
}
