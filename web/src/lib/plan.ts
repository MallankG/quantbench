// What the database knows, and a query plan in words.
import type { Condition, Measure, Plan } from '@/api/types'

export interface Column { name: string; words: string; money?: boolean; group?: boolean }
export const tables: Record<string, { words: string; columns: Column[] }> = {
  quotes: {
    words: 'best prices: one row for every change of the best buy or sell price',
    columns: [
      { name: 'spread', words: 'gap between the best buy and sell price', money: true },
      { name: 'mid', words: 'middle of the best buy and sell price', money: true },
      { name: 'bid', words: 'best price that a buyer offers', money: true },
      { name: 'ask', words: 'best price that a seller wants', money: true },
      { name: 'bid_qty', words: 'shares wanted at the best buy price' },
      { name: 'ask_qty', words: 'shares on offer at the best sell price' },
      { name: 'imbalance', words: 'more buyers (+1) or more sellers (−1)' },
    ],
  },
  trades: {
    words: 'trades: one row for every time that shares changed hands',
    columns: [
      { name: 'qty', words: 'shares in the trade' },
      { name: 'price', words: 'price of the trade', money: true },
      { name: 'notional', words: 'dollars that changed hands', money: true },
      { name: 'aggressor', words: 'who did not want to wait: buyer or seller', group: true },
      { name: 'kind', words: 'kind of trade: normal, hidden or auction', group: true },
    ],
  },
  events: {
    words: 'all events: every order, cancel and trade',
    columns: [
      { name: 'qty', words: 'shares in the message' },
      { name: 'price', words: 'price in the message', money: true },
      { name: 'type', words: 'kind of event: add, cancel, trade and so on', group: true },
    ],
  },
}
export const functions: Record<string, string> = {
  avg: 'average', max: 'highest', min: 'lowest', sum: 'total', count: 'number of rows', last: 'last', first: 'first', stddev: 'typical swing of the', vwap: 'average price by shares', twavg: 'average over time of the',
}
export const wordsFor = (table: string, column: string) => tables[table]?.columns.find((c) => c.name === column)?.words ?? column
export const isMoney = (table: string, column: string) => tables[column.startsWith('quote.') ? 'quotes' : table]?.columns.find((c) => c.name === column.replace('quote.', ''))?.money ?? false
export const nameOf = (m: Measure) => m.as ?? (m.col ? `${m.fn}_${m.col}` : m.fn)

const some = (x: string | string[]) => (Array.isArray(x) ? x.join(' and ') : x)
const nouns: Record<string, string> = { quotes: 'best prices', trades: 'trades', events: 'events' }
const units: Record<string, string> = { ms: 'thousandth of a second', s: 'second', m: 'minute', h: 'hour' }
const ops: Record<Condition['op'], string> = { '=': 'is', '!=': 'is not', '<': 'is below', '<=': 'is at most', '>': 'is above', '>=': 'is at least', in: 'is one of' }

export function inWords(p: Plan) {
  const measures = p.select.map((s) => (typeof s === 'string' ? s : s.fn === 'count' ? 'number of rows' : s.fn === 'vwap' ? 'average price, where bigger trades count for more' : `${functions[s.fn] ?? s.fn} ${s.col ?? ''}`.trim()))
  const groups = (p.group_by ?? []).map((g) => {
    const m = /^bucket:(\d+)(ms|s|m|h)$/.exec(g)
    return m ? `each ${m[1] === '1' ? units[m[2]] : `${m[1]} ${units[m[2]]}s`}` : `each ${g}`
  })
  const filters = (p.where ?? []).map((w) => `${w.col} ${ops[w.op]} ${Array.isArray(w.value) ? w.value.join(', ') : w.value}`)
  const order = p.order_by?.[0]
  return [
    `Read the ${nouns[p.table] ?? p.table} of ${some(p.symbol)}`,
    p.from && p.to ? ` from ${p.from} to ${p.to}` : '',
    filters.length ? `, only where ${filters.join(' and ')}` : '',
    p.asof ? ', with the best prices just before each one' : '',
    groups.length ? `. For ${groups.join(' and ')}, work out: ` : '. Work out: ',
    measures.join(', '),
    '.',
    order ? ` Sort by ${order.col}, ${order.dir === 'desc' ? 'highest' : 'lowest'} first` : '',
    order && p.limit ? ` and show ${p.limit === 1 ? 'only the first' : `the first ${p.limit}`}.` : order ? '.' : '',
  ].join('')
}
