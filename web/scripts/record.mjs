// Records the examples that the site shows when the server does not answer.
//
//   node scripts/record.mjs https://address-of-the-server   real answers
//   node scripts/record.mjs --sample                        placeholders from the test mock, marked as such
//   node scripts/record.mjs --trials trials.jsonl           the log of a real research run
import { readFileSync, writeFileSync } from 'node:fs'
import { createHash } from 'node:crypto'

const file = (name) => new URL(`../src/recorded/${name}.json`, import.meta.url)
const write = (name, data) => { writeFileSync(file(name), `${JSON.stringify(data)}\n`); console.log(`recorded ${name}`) }
const today = new Date().toISOString().slice(0, 10)
const arg = process.argv[2]

if (arg === '--trials') {
  const lines = readFileSync(process.argv[3], 'utf8').trimEnd().split('\n')
  write('trials', { sample: false, recorded: JSON.parse(lines.at(-1)).time.slice(0, 10), lines })
} else if (arg === '--sample' || arg?.startsWith('http')) {
  const sample = arg === '--sample'
  const mock = sample && (await import('../tests/mock/server.ts'))
  const ask = async (path, body) => {
    const method = body ? 'POST' : 'GET'
    if (sample) return mock.answer(method, `/api${path}`, body)
    const res = await fetch(`${arg.replace(/\/$/, '')}/api${path}`, { method, body: body && JSON.stringify(body), headers: body && { 'Content-Type': 'application/json' } })
    if (!res.ok) throw new Error(`${path}: ${res.status} ${await res.text()}`)
    return res.json()
  }
  const health = await ask('/health')
  const save = async (name, path, body) => {
    const answer = await ask(path, body)
    write(name, { sample, recorded: today, commit: sample ? '' : health.commit, request: { path, ...(body && { body }) }, answer })
    return answer
  }
  const [day, symbol] = [health.days[0], health.symbols[0]]
  const option = { type: 'put', style: 'american', spot: 36, strike: 40, rate: 0.06, dividend: 0, vol: 0.2, years: 1 }
  await save('health', '/health')
  const candles = await save('candles', `/candles?day=${day}&symbol=${symbol}&bucket=1m`)
  const middle = candles[Math.floor(candles.length / 3)].t
  const time = typeof middle === 'number' ? new Date(middle / 1e6).toISOString().slice(11, 19) : middle
  await save('book', `/book?day=${day}&symbol=${symbol}&time=${time}&levels=8`)
  await save('query', '/query', { table: 'quotes', day, symbol, select: [{ fn: 'avg', col: 'spread', as: 'avg_spread' }], group_by: ['bucket:1m'], order_by: [{ col: 'avg_spread', dir: 'desc' }], limit: 10 })
  const questions = await save('ask', '/ask')
  await save('ask-answer', '/query', questions[0].plan)
  await save('price', '/price', option)
  const { vol: _, ...rest } = option
  await save('implied-vol', '/implied-vol', { ...rest, price: 5.38 })
  await save('backtest', '/backtest', { day, symbol, strategy: 'maker', params: { quote_qty: 100, max_position: 1000 }, latency_us: 100, fee_per_share: -0.002, fill_rule: 'queue' })
  await save('hedge', '/hedge', { source: 'simulated', rebalances: [5, 10, 21, 42, 84, 168], cost_per_share: 0.005, paths: 2000 })
  await save('predict', '/predict', { day, symbol, time })
  if (sample) write('trials', { sample: true, recorded: today, lines: sampleTrials() })
} else {
  console.error('Say where the server is, or --sample, or --trials FILE. See the top of this file.')
  process.exit(1)
}

// A made-up log in the format of python/research/trial_log.py, with a real chain.
function sampleTrials() {
  const score = (mean, tries) => ({ intervals: 1950, mean, sharpe: mean / 9, chance_above_zero: mean > 0 ? 0.93 : 0.21, tries, best_sharpe_by_luck: 0.01 * tries, chance_above_zero_after_tries: mean > 0 ? 0.93 - 0.06 * tries : 0.08 })
  const run = (hypothesis, settings, days, gains, tries) => ({ kind: 'backtest', hypothesis, settings, days, result: { by_day: gains.map((g, i) => ({ day: days === 'check' ? '2026-01-16' : `2026-01-${String(5 + i).padStart(2, '0')}`, profit_after_costs: 20 + g, profit_before_costs: 26 + g, fills: 900 + 13 * i, improvement: g })), profit: score(20, tries), improvement: score(gains.reduce((a, b) => a + b, 0) / gains.length / 10, tries) } })
  const base = { half_spread: 0.01, skew_per_100: 0.005, signal_move: 0 }
  const entries = [
    run('Placeholder: the normal settings, to have something to compare with.', base, 'explore', [0, 0, 0, 0, 0], 1),
    run('Placeholder: a wider quote should earn more for each fill, but fill less often.', { ...base, half_spread: 0.02 }, 'explore', [-4.1, 1.2, -6.3, -2.2, 0.4], 2),
    run('Placeholder: leaning with the order flow should avoid some bad fills.', { ...base, signal_move: 0.002 }, 'explore', [5.2, 3.1, -0.8, 6.4, 4.4], 3),
    { kind: 'refused', hypothesis: 'Placeholder: look at the final days to be sure.', settings: { days: 'final', signal_move: 0.002 }, error: { code: 'closed_days', message: 'The final days are closed.' } },
    run('Placeholder: does it still help on a later day?', { ...base, signal_move: 0.002 }, 'check', [2.6], 3),
    { kind: 'report', verdict: 'supported', text: 'Placeholder: one setting helped on four of five days and on the later day.' },
  ]
  let previous = '0'.repeat(64)
  return entries.map((e, i) => {
    const line = JSON.stringify({ n: i + 1, time: `${today}T12:0${i}:00+00:00`, market: 'sample', versions: { data: 'sample', code: 'sample', engine: 'sample' }, ...e, previous }).replaceAll('":', '": ').replaceAll(',"', ', "')
    previous = createHash('sha256').update(`${line}\n`).digest('hex')
    return line
  })
}
