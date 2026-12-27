import { Bot, Database, FileClock, Radio, ScanLine, Search, ShieldCheck, Sigma, type LucideIcon } from 'lucide-react'
import type { PageId } from '@/lib/pages'

export type PartId = 'feed' | 'reader' | 'database' | 'query' | 'backtest' | 'options' | 'ai' | 'risk'
interface Part {
  name: string
  tag: string // a few words under the name
  icon: LucideIcon
  simple: string
  engineer: string
  goesIn: string
  comesOut: string
  link?: { page: PageId; section?: string; text: string }
}

export const parts: Record<PartId, Part> = {
  feed: {
    name: 'Market feed', tag: 'LatencyEngine', icon: Radio,
    simple: 'Every order, cancel and trade in the market, one after the other. They come from a file with a whole trading day, or live from LatencyEngine, a small stock exchange that is the sister project of this one.',
    engineer: 'Nasdaq ITCH 5.0: binary, big-endian, one message per event. Read from a length-prefixed day file, or received over UDP from LatencyEngine with lost packets repaired.',
    goesIn: 'What traders do: place, cancel and trade.', comesOut: 'A stream of short messages in exact order.',
    link: { page: 'about', section: 'sister', text: 'About LatencyEngine' },
  },
  reader: {
    name: 'Message reader', tag: 'bytes to events', icon: ScanLine,
    simple: 'Turns raw bytes into facts: who, what, how many, at which price. It checks each message first, because one broken message must not spoil a day.',
    engineer: 'A decoder over le::itch::parse that emits one fixed-size Event per message, plus quotes and trades from a rebuilt order book. Prices stay integers (1/10,000 dollar), so nothing is ever rounded.',
    goesIn: 'Bytes from the feed.', comesOut: 'Events, quotes and trades.',
  },
  database: {
    name: 'Tick database', tag: 'every event, packed', icon: Database,
    simple: 'Keeps every single event of the day, squeezed into little space, and finds any of them quickly. Everything to the right of it reads from here.',
    engineer: 'Columnar files per day and stock, in blocks of 65,536 rows. Delta coding and SIMD bit-packing, min and max per block for skipping, a checksum per block, memory-mapped reads.',
    goesIn: 'Events, quotes and trades.', comesOut: 'Any part of the day, in order.',
    link: { page: 'database', text: 'Explore a day' },
  },
  query: {
    name: 'Query engine', tag: 'questions and answers', icon: Search,
    simple: 'Answers questions such as "in which minute was the gap between buyers and sellers widest?" It always shows what it read to get there.',
    engineer: 'A typed plan in JSON, checked against the real columns before it runs. Vectorized operators on batches, block skipping, as-of joins, and threads that steal work from busy ones.',
    goesIn: 'A question, written as a small plan.', comesOut: 'A table, and how many rows it read.',
    link: { page: 'database', section: 'query', text: 'Build a question' },
  },
  backtest: {
    name: 'Backtester', tag: 'replays the day', icon: FileClock,
    simple: 'Plays the day again and lets a trading strategy take part. Your simulated order waits in the line like everybody else, so it only trades when it really would have.',
    engineer: 'Event-driven replay with per-order queue position, a delay between seeing and acting, fees, and a hash over the result, so that two equal runs can be proven equal.',
    goesIn: 'A day, a strategy, a delay, fees.', comesOut: 'Fills, position, profit before and after costs.',
    link: { page: 'backtest', text: 'Run a test' },
  },
  options: {
    name: 'Options pricer', tag: 'five methods', icon: Sigma,
    simple: 'Works out what an option is worth, in five different ways. When they agree, the sums are right. The model behind them can still be wrong. It also says how much stock cancels out small moves of the option.',
    engineer: 'Black-Scholes, binomial tree, finite differences, Monte Carlo and Longstaff-Schwartz, with Greeks by automatic differentiation and implied volatility by Newton with bisection as a fallback.',
    goesIn: 'Stock price, strike, time, volatility.', comesOut: 'A price, its error, and the hedge size.',
    link: { page: 'options', text: 'Price an option' },
  },
  ai: {
    name: 'AI features', tag: 'suggests, never orders', icon: Bot,
    simple: 'Three helpers: one turns a question into a query, one guesses the next small price move, one tries out research ideas. None of them can send an order.',
    engineer: 'A language model that may only fill in the typed plan, an MLPLOB network with hand-written C++ inference, and a research agent limited to an approved list of settings with an append-only trial log.',
    goesIn: 'Questions, order book data, ideas.', comesOut: 'Plans, probabilities, test reports.',
    link: { page: 'ai', text: 'See all three' },
  },
  risk: {
    name: 'Risk gate', tag: 'fixed limits', icon: ShieldCheck,
    simple: 'The last check before an order goes out. Too big, too many, too far from the price, too fast: refused. Its limits are plain numbers that no strategy and no AI can change.',
    engineer: 'le::RiskGate: integer comparisons for order size, worst-case position, price collar and message rate, plus a one-way kill switch. It runs after the model, for every order.',
    goesIn: 'Orders that a strategy wants to send.', comesOut: 'Yes, or no with the reason.',
    link: { page: 'ai', section: 'fence', text: 'Try to get past it' },
  },
}

export const wires: [PartId, PartId][] = [
  ['feed', 'reader'], ['reader', 'database'],
  ['database', 'query'], ['database', 'backtest'], ['database', 'options'],
  ['options', 'backtest'], ['ai', 'query'], ['ai', 'backtest'], ['backtest', 'risk'],
]

// One message on its way through the system. Everything in it is made up.
export interface Stop { part: PartId; from?: PartId; simple: string; engineer: string }
export const journey: Stop[] = [
  { part: 'feed', simple: 'Somebody wants to buy 100 shares of BOLT at $42.61. The exchange tells everyone, in one short message.', engineer: '' },
  { part: 'reader', from: 'feed', simple: 'The bytes become facts: a new order, buy, 100 shares of BOLT, $42.61, at 09:41:07.', engineer: 'Event{type=Add, side=Buy, qty=100, price=426100, ts=34867000000000}. The length and every field are checked before anything else sees it.' },
  { part: 'database', from: 'reader', simple: 'It becomes one row. Only the difference to the row before is stored, so it takes very little space.', engineer: 'One value per column. The time goes in as a delta to the previous row, the price as an offset from the block minimum, both bit-packed.' },
  { part: 'query', from: 'database', simple: 'Later somebody asks: how wide was the gap that minute? This row is read again, together with its neighbours.', engineer: 'bucket:1m, avg(spread). Blocks whose time range does not touch the question are never decoded.' },
  { part: 'options', from: 'database', simple: 'The stock price has moved a cent, so the option on it is worth a little more, and the hedge changes too.', engineer: 'The spot comes from the last mid price. Delta says how many shares the hedge needs now.' },
  { part: 'ai', simple: 'The model sees one more buyer than before. It leans a tiny bit towards "up".', engineer: 'The last window of book states goes in, and softmax over down, flat, up comes out. No allocation while it runs.' },
  { part: 'backtest', from: 'ai', simple: 'In the replay, this new order stands in the line behind yours. If it ever trades, yours would have traded first.', engineer: 'The order gets an arrival number at its price level. A trade against a later arrival number fills the simulated order.' },
  { part: 'risk', from: 'backtest', simple: 'The strategy wants to move its own order. Fixed limits decide whether it may. Here the message ends its journey.', engineer: 'approve(side, qty, price, reference, now) returns Ok, or the first limit that was broken.' },
]

// The message itself: an ITCH 5.0 "Add Order", 36 bytes, highest byte first.
export function addOrderBytes(o: { locate: number; tracking: number; ns: bigint; id: bigint; side: 'B' | 'S'; shares: number; stock: string; price: number }) {
  const big = (v: bigint, n: number) => Array.from({ length: n }, (_, i) => Number((v >> BigInt(8 * (n - 1 - i))) & 0xffn))
  const text = (s: string, n: number) => [...s.padEnd(n)].map((c) => c.charCodeAt(0))
  return [
    ...text('A', 1), ...big(BigInt(o.locate), 2), ...big(BigInt(o.tracking), 2), ...big(o.ns, 6), ...big(o.id, 8),
    ...text(o.side, 1), ...big(BigInt(o.shares), 4), ...text(o.stock, 8), ...big(BigInt(o.price), 4),
  ]
}
export const example = addOrderBytes({ locate: 7, tracking: 0, ns: 34_867_000_000_000n, id: 48_213n, side: 'B', shares: 100, stock: 'BOLT', price: 426_100 })
journey[0].engineer = `ITCH "Add Order", ${example.length} bytes: ${example.map((b) => b.toString(16).padStart(2, '0')).join(' ')}`
