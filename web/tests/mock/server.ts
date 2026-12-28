// A stand-in for the C++ server, for development and tests only. It answers in
// the shape of docs/CONTRACTS.md, section 4, out of its own small made-up day.
// It never becomes part of the site.
import { createHash } from 'node:crypto'
import type { BacktestInputs, Book, Candle, HedgeInputs, OptionInputs, Plan, PredictInputs, Question } from '../../src/api/types.ts'
import { payoff, treePrice } from '../../src/lib/option.ts'

const DAY = '2026-01-05'
const OPEN = 9.5 * 3600
const CLOSE = 10.5 * 3600
const START: Record<string, number> = { ACME: 187.42, BOLT: 42.65, CRUX: 9.58 }

// A small random number generator with a seed: the same day every time.
function dice(seed: number) {
  let a = seed
  return () => {
    a = (a + 0x6d2b79f5) | 0
    let t = Math.imul(a ^ (a >>> 15), 1 | a)
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296
  }
}
const clock = (s: number, digits = 0) => {
  const two = (n: number) => String(Math.floor(n)).padStart(2, '0')
  return `${two(s / 3600)}:${two((s % 3600) / 60)}:${digits ? (s % 60).toFixed(digits).padStart(3 + digits, '0') : two(s % 60)}`
}
const cents = (x: number) => Math.round(x * 100) / 100
const small = (x: number) => Math.round(x * 1e4) / 1e4
export const seconds = (t: string) => { const [h, m, s = '0'] = t.split(':'); return Number(h) * 3600 + Number(m) * 60 + Number(s) }

interface Quote { t: number; bid: number; ask: number; bid_qty: number; ask_qty: number }
interface Trade { t: number; price: number; qty: number; aggressor: string; kind: string }
const days = new Map<string, { quotes: Quote[]; trades: Trade[] }>()
function day(symbol: string) {
  const known = days.get(symbol)
  if (known) return known
  const r = dice([...symbol].reduce((n, c) => n * 31 + c.charCodeAt(0), 7))
  const quotes: Quote[] = []
  const trades: Trade[] = []
  let mid = START[symbol]
  let drift = 0
  for (let t = OPEN; t < CLOSE; t += 0.5) {
    const busy = 1 + 2 * Math.exp(-(t - OPEN) / 600)
    drift = drift * 0.995 + (r() - 0.5) * 0.0006
    mid += START[symbol] * (drift + (r() - 0.5) * 2) * 0.00008 * busy
    const half = Math.max(0.005, START[symbol] * 0.00004 * busy * (0.6 + r()))
    const lots = () => 100 * (1 + Math.floor(r() * 9))
    const q = { t, bid: cents(mid - half), ask: cents(mid + half), bid_qty: lots(), ask_qty: lots() }
    if (q.ask <= q.bid) q.ask = cents(q.bid + 0.01)
    quotes.push(q)
    if (r() < 0.35 * busy) {
      const buys = r() < 0.5 + drift * 300
      trades.push({ t: t + 0.2, price: buys ? q.ask : q.bid, qty: 10 * Math.ceil(r() ** 3 * 60), aggressor: buys ? 'buy' : 'sell', kind: r() < 0.08 ? 'hidden' : 'visible' })
    }
  }
  const made = { quotes, trades }
  days.set(symbol, made)
  return made
}

export class Refusal extends Error {
  status: number
  code: string
  choices?: string[]
  constructor(status: number, code: string, message: string, choices?: string[]) { super(message); this.status = status; this.code = code; this.choices = choices }
}
const known = (symbol: string) => {
  if (!(symbol in START)) throw new Refusal(400, 'unknown_symbol', `There is no stock ${symbol}.`, Object.keys(START))
  return symbol
}

function candles(symbol: string, bucket: string): Candle[] {
  const m = /^(\d+)(s|m|h)$/.exec(bucket)
  if (!m) throw new Refusal(400, 'bad_bucket', 'A bucket is a number and s, m or h.')
  const width = Number(m[1]) * { s: 1, m: 60, h: 3600 }[m[2] as 's']
  const out = new Map<number, Candle>()
  for (const t of day(known(symbol)).trades) {
    const at = Math.floor(t.t / width) * width
    const c = out.get(at)
    if (!c) out.set(at, { t: clock(at), o: t.price, h: t.price, l: t.price, c: t.price, v: t.qty })
    else { c.h = Math.max(c.h, t.price); c.l = Math.min(c.l, t.price); c.c = t.price; c.v += t.qty }
  }
  return [...out.values()]
}

function book(symbol: string, time: string, levels: number): Book {
  const { quotes, trades } = day(known(symbol))
  const at = seconds(time)
  const q = quotes.findLast((x) => x.t <= at) ?? quotes[0]
  const last = trades.findLast((x) => x.t <= at)
  const r = dice(Math.round(q.t * 2))
  const side = (from: number, step: number, first: number) => Array.from({ length: levels }, (_, i) => {
    const qty = i ? 100 * (2 + Math.floor(r() * (8 + i * 2))) : first
    return [cents(from + step * i), qty, 1 + Math.floor((qty / 100) * (0.3 + r() * 0.5))] as [number, number, number]
  })
  return { ts: clock(at), bids: side(q.bid, -0.01, q.bid_qty), asks: side(q.ask, 0.01, q.ask_qty), trading: true, last_trade: last ? { price: last.price, qty: last.qty } : null }
}

const COLUMNS: Record<string, string[]> = {
  quotes: ['bid', 'ask', 'bid_qty', 'ask_qty', 'spread', 'mid', 'imbalance'], trades: ['qty', 'price', 'notional', 'aggressor', 'kind'], events: ['qty', 'price', 'type'],
}
type Row = Record<string, number | string>
function rowsOf(table: string, symbol: string): Row[] {
  const { quotes, trades } = day(known(symbol))
  if (table === 'quotes') return quotes.map((q) => ({ ...q, spread: small(q.ask - q.bid), mid: (q.bid + q.ask) / 2, imbalance: (q.bid_qty - q.ask_qty) / (q.bid_qty + q.ask_qty) }))
  if (table === 'trades') return trades.map((t) => ({ ...t, notional: t.price * t.qty }))
  return quotes.map((q, i) => ({ t: q.t, qty: q.bid_qty, price: q.bid, type: ['add', 'delete', 'add', 'execute', 'replace'][i % 5] }))
}
function query(plan: Plan) {
  const names = COLUMNS[plan.table]
  if (!names) throw new Refusal(400, 'unknown_table', `There is no table ${plan.table}.`, Object.keys(COLUMNS))
  const symbol = Array.isArray(plan.symbol) ? plan.symbol[0] : plan.symbol
  const [from, to] = [seconds(plan.from ?? '09:30'), seconds(plan.to ?? '16:00')]
  const check = (col: string) => { if (!names.includes(col)) throw new Refusal(400, 'unknown_column', `The table ${plan.table} has no column ${col}.`, names) }
  const all = rowsOf(plan.table, symbol)
  const inTime = all.filter((r) => (r.t as number) >= from && (r.t as number) < to)
  const hit = inTime.filter((r) => (plan.where ?? []).every((w) => {
    check(w.col)
    const [a, b] = [r[w.col] as number, w.value as number]
    return { '=': a === b, '!=': a !== b, '<': a < b, '<=': a <= b, '>': a > b, '>=': a >= b, in: Array.isArray(w.value) && w.value.includes(a) }[w.op]
  }))
  const by = plan.group_by?.[0]
  const width = by?.startsWith('bucket:') ? { '1m': 60, '5m': 300, '1s': 1 }[by.slice(7)] ?? 60 : 0
  if (by && !width) check(by)
  const groups = Map.groupBy(hit, (r) => (width ? clock(Math.floor((r.t as number) / width) * width) : by ? r[by] : ''))
  const work = (fn: string, col: string | undefined, rows: Row[]) => {
    if (fn === 'count') return rows.length
    if (fn === 'vwap') return small(rows.reduce((n, r) => n + (r.notional as number), 0) / rows.reduce((n, r) => n + (r.qty as number), 0))
    check(col!)
    const v = rows.map((r) => r[col!] as number)
    const sum = v.reduce((a, b) => a + b, 0)
    const mean = sum / v.length
    return small({ sum, avg: mean, twavg: mean, min: Math.min(...v), max: Math.max(...v), first: v[0], last: v[v.length - 1], stddev: Math.sqrt(v.reduce((n, x) => n + (x - mean) ** 2, 0) / v.length) }[fn] ?? 0)
  }
  const measures = plan.select.map((s) => (typeof s === 'string' ? { fn: 'last', col: s, as: s } : { ...s, as: s.as ?? `${s.fn}_${s.col}` }))
  const columns = [...(by ? [{ name: width ? 'bucket' : by, type: width ? 'time' : 'text' }] : []), ...measures.map((m) => ({ name: m.as, type: 'number' }))]
  let rows = [...groups].map(([key, list]) => [...(by ? [key] : []), ...measures.map((m) => work(m.fn, m.col, list))])
  const order = plan.order_by?.[0]
  if (order) {
    const i = columns.findIndex((c) => c.name === order.col)
    rows.sort((a, b) => ((a[i] as number) - (b[i] as number)) * (order.dir === 'desc' ? -1 : 1))
  }
  rows = rows.slice(0, plan.limit ?? 1000)
  const blocks = 12
  const read = Math.max(1, Math.ceil((blocks * (Math.min(to, CLOSE) - Math.max(from, OPEN))) / (CLOSE - OPEN)))
  return { columns, rows, stats: { rows_scanned: inTime.length, rows_matched: hit.length, blocks_read: read, blocks_skipped: blocks - read, micros: 180 + inTime.length / 40, threads: 2 }, plan, notes: [] }
}

const ask: Question[] = [
  { id: 'widest', question: 'Which minute had the widest ACME spread?', note: 'An average over every quote in the minute. A single wide quote counts little.', plan: { table: 'quotes', day: DAY, symbol: 'ACME', from: '09:30', to: '10:30', group_by: ['bucket:1m'], select: [{ fn: 'avg', col: 'spread', as: 'avg_spread' }], order_by: [{ col: 'avg_spread', dir: 'desc' }], limit: 1 } },
  { id: 'side', question: 'Did buyers or sellers push BOLT more?', plan: { table: 'trades', day: DAY, symbol: 'BOLT', from: '09:30', to: '10:30', group_by: ['aggressor'], select: [{ fn: 'sum', col: 'qty', as: 'shares' }], order_by: [{ col: 'shares', dir: 'desc' }], limit: 5 } },
  { id: 'volume', question: 'How many CRUX shares traded in each minute?', plan: { table: 'trades', day: DAY, symbol: 'CRUX', from: '09:30', to: '10:30', group_by: ['bucket:1m'], select: [{ fn: 'sum', col: 'qty', as: 'shares' }], limit: 500 } },
  { id: 'vwap', question: 'What was the average price of large ACME trades?', plan: { table: 'trades', day: DAY, symbol: 'ACME', from: '09:30', to: '10:30', where: [{ col: 'qty', op: '>=', value: 300 }], select: [{ fn: 'vwap', as: 'average_price' }, { fn: 'count', as: 'trades' }] } },
  // The words of the real server, so that a test can press it on either one.
  { id: 'minute-candles', question: 'What did BOLT do in its first ten minutes?', note: 'First, highest, lowest and last price of each minute, and the shares traded.', plan: { table: 'trades', day: DAY, symbol: 'BOLT', from: '09:30', to: '09:40', group_by: ['bucket:1m'], select: [{ fn: 'first', col: 'price', as: 'open' }, { fn: 'max', col: 'price', as: 'high' }, { fn: 'min', col: 'price', as: 'low' }, { fn: 'last', col: 'price', as: 'close' }, { fn: 'sum', col: 'qty', as: 'shares' }] } },
]

const number = (v: unknown, name: string, from: number, to: number) => {
  if (typeof v !== 'number' || !(v >= from && v <= to)) throw new Refusal(400, `bad_${name}`, `${name} must be between ${from} and ${to}.`)
  return v
}
function price(o: OptionInputs) {
  number(o.spot, 'spot', 1e-4, 1e7); number(o.strike, 'strike', 1e-4, 1e7); number(o.vol, 'vol', 0.001, 5); number(o.years, 'years', 1e-4, 30)
  const r = dice(Math.round(o.spot * 100 + o.vol * 1000))
  const at = (part: Partial<OptionInputs>, steps = 120) => treePrice({ ...o, ...part }, steps)
  const best = treePrice(o, 600)
  const [h, up, down] = [o.spot * 0.01, at({ spot: o.spot * 1.01 }), at({ spot: o.spot * 0.99 })]
  const greeks = { delta: (up - down) / (2 * h), gamma: (up - 2 * at({}) + down) / h ** 2, vega: (at({ vol: o.vol + 0.01 }) - at({ vol: o.vol - 0.01 })) / 0.02, theta: (at({ years: o.years * 0.99 }) - at({})) / (o.years * 0.01) }
  const luck = Math.max(best, 0.05) * 0.0035
  const american = o.style === 'american'
  const near = (k: number, bias = 0) => best + (r() - 0.5) * k + bias
  return {
    methods: [
      { name: 'Black-Scholes formula', price: treePrice({ ...o, style: 'european' }, 600), error: american ? null : 0, micros: 0.21, ...greeks, note: american ? 'Prices the European version. It ignores the right to use the option early, so it is a lower limit here.' : 'Exact for this model.' },
      { name: 'Binomial tree', price: near(luck / 20), error: luck / 14, micros: 640, ...greeks, note: 'Tree with 501 steps.' },
      { name: 'Finite differences', price: near(luck / 20), error: luck / 11, micros: 2100, ...greeks, note: 'Grid of 500 prices by 125 times.' },
      ...(american ? [{ name: 'Longstaff-Schwartz', price: near(luck, -luck * 0.7), error: luck * 1.2, micros: 151_000, ...greeks, gamma: null, theta: null, note: '100,000 random paths. The option can be used on 50 dates only, so the price is usually a little low.' }]
        : [{ name: 'Monte Carlo', price: near(luck), error: luck * 1.1, micros: 6400, ...greeks, note: '100,000 random paths.' }]),
    ],
    reference: best,
  }
}
function impliedVol(o: OptionInputs & { price: number }) {
  const value = (vol: number) => treePrice({ ...o, vol }, 150)
  if (o.price < Math.max(payoff(o, o.spot), 0) || value(4) < o.price) throw new Refusal(400, 'no_vol', 'No volatility gives this price. It is below what the option is worth right now, or above what it can ever be worth.')
  let [low, high, vol] = [0.001, 5, 0.5]
  const iterations: { vol: number; price: number; step: 'start' | 'newton' | 'bisect' }[] = []
  let step: 'start' | 'newton' | 'bisect' = 'start'
  for (let i = 0; i < 40; i++) {
    const p = value(vol)
    iterations.push({ vol, price: p, step })
    if (Math.abs(p - o.price) < 1e-7) break
    if (p > o.price) high = vol
    else low = vol
    const slope = (value(vol * 1.001) - p) / (vol * 0.001)
    const next = vol - (p - o.price) / slope
    if (slope > 1e-6 && next > low && next < high) { vol = next; step = 'newton' } else { vol = (low + high) / 2; step = 'bisect' }
  }
  return { vol, iterations }
}

function backtest(b: BacktestInputs) {
  const { quotes, trades } = day(known(b.symbol))
  const r = dice(b.strategy.length * 7 + 3)
  const size = b.params.quote_qty ?? 100
  const most = b.params.max_position ?? 1000
  const chance = (b.fill_rule === 'queue' ? 0.2 : 0.09) / (1 + b.latency_us / 20_000)
  let [position, cash, shares, largest, rejected] = [0, 0, 0, 0, 0]
  const fills: { t: string; side: string; price: number; qty: number; cause: string }[] = []
  const curve: { t: string; before: number; after: number; position: number; mid: number }[] = []
  let next = OPEN + 60
  for (const t of trades) {
    const q = quotes[Math.min(quotes.length - 1, Math.floor((t.t - OPEN) * 2))]
    const mid = (q.bid + q.ask) / 2
    if (t.t > OPEN + 60 && r() < chance * (b.strategy === 'maker' ? 1 : 0.8)) {
      const buy = t.aggressor === 'sell'
      const qty = Math.min(size, t.qty)
      if (Math.abs(position + (buy ? qty : -qty)) > most) rejected++
      else {
        const paid = buy ? q.bid : q.ask
        position += buy ? qty : -qty
        cash -= (buy ? qty : -qty) * paid
        shares += qty
        largest = Math.max(largest, Math.abs(position))
        fills.push({ t: clock(t.t, 3), side: buy ? 'buy' : 'sell', price: paid, qty, cause: b.fill_rule === 'queue' && r() < 0.6 ? 'later order traded' : 'worse price traded' })
      }
    }
    if (t.t >= next) {
      const before = cash + position * mid
      curve.push({ t: clock(t.t), before: small(before), after: small(before - shares * b.fee_per_share), position, mid })
      next += 15
    }
  }
  const last = curve[curve.length - 1]
  return {
    summary: { pnl_before: last.before, pnl_after: last.after, fills: fills.length, shares, max_position: largest, rejected },
    curve, fills: fills.slice(0, 200), hash: createHash('sha256').update(JSON.stringify([b, fills])).digest('hex').slice(0, 16), micros: 41_800,
    caveat: 'Nobody in the past could react to our orders, and hidden orders are only partly known, so real fills would differ.',
  }
}
function hedge(h: HedgeInputs) {
  // The same demands as hedge_answer and hedge_tape in the C++ server: a day, a stock, and
  // options so short that at least three fit into the made-up half hour.
  if (h.source === 'tape') {
    if (!h.day || !h.symbol) throw new Refusal(400, 'missing_key', 'The body needs "day" as text.')
    known(h.symbol)
    if (29 / (h.minutes ?? 60) < 4) throw new Refusal(400, 'too_short', 'the day is too short for options of this length: at least 3 are needed after a first stretch for volatility')
  }
  const r = dice(11)
  const percent = 40 // all numbers are in percent of an option's price of 2.50 dollars
  const points = h.rebalances.map((n) => {
    const error = (h.source === 'tape' ? 1.35 : 1) * (1.9 / Math.sqrt(n)) * (1 + (r() - 0.5) * 0.05) + (h.source === 'tape' ? 0.06 : 0)
    return { rebalances: n, error: small(percent * error), cost: small(percent * h.cost_per_share * (0.9 + 0.34 * Math.sqrt(n))), error_se: small(percent * error / Math.sqrt(2 * h.paths)) }
  })
  return { points, unit: "percent of the option's price", caveat: h.source === 'tape' ? 'The stock moves as in the made-up day, repeated in random order.' : 'The simulated stock follows the same model as the pricer, so the rule should hold here.' }
}
function predict(p: PredictInputs) {
  const { quotes } = day(known(p.symbol))
  const q = quotes[Math.max(0, Math.min(quotes.length - 1, Math.floor((seconds(p.time) - OPEN) * 2)))]
  const lean = (q.bid_qty - q.ask_qty) / (q.bid_qty + q.ask_qty)
  const e = [Math.exp(-lean), Math.exp(0.7), Math.exp(lean)]
  const sum = e[0] + e[1] + e[2]
  return { probs: { down: e[0] / sum, flat: e[1] / sum, up: e[2] / sum }, micros: 38, caveat: 'The model learned from real days. On a made-up market, its guess shows that the code runs, not that it is right.' }
}

export function answer(method: string, url: string, body: unknown): unknown {
  const { pathname, searchParams: q } = new URL(url, 'http://mock')
  const p = `${method} ${pathname}`
  switch (p) {
    case 'GET /api/health': return { ok: true, version: '0.1.0', commit: 'mock000', data: 'made-up', days: [DAY], symbols: Object.keys(START), uptime_s: 12 }
    case 'GET /api/ask': return ask
    case 'GET /api/candles': return candles(q.get('symbol') ?? '', q.get('bucket') ?? '1m')
    case 'GET /api/book': return book(q.get('symbol') ?? '', q.get('time') ?? '10:00', Number(q.get('levels') ?? 8))
    case 'POST /api/query': return query(body as Plan)
    case 'POST /api/price': return price(body as OptionInputs)
    case 'POST /api/implied-vol': return impliedVol(body as OptionInputs & { price: number })
    case 'POST /api/backtest': return backtest(body as BacktestInputs)
    case 'POST /api/hedge': return hedge(body as HedgeInputs)
    case 'POST /api/predict': return predict(body as PredictInputs)
  }
  throw new Refusal(404, 'not_found', `There is nothing at ${pathname}.`)
}
