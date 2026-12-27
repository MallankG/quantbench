import type { Result } from '@/api/types'
import type { Word } from '../glossary'
import data from '../data/results.json'

// A copy of results/*.json, made by `npm run sync-results`.
export interface Curve {
  id: string; suite: string; title: string
  x: { label: string; unit?: string; log?: boolean }
  y: { label: string; unit?: string; log?: boolean }
  series: { name: string; points: [x: number, y: number, error?: number][] }[]
  note?: string
}
export const results = data.results as Result[]
export const curves = data.curves as unknown as Curve[]

// The order in which they appear on the scores page.
export const suites: { id: string; name: string; question: string; unit?: Word }[] = [
  { id: 'option-prices', name: 'Option prices', question: 'Do the pricing methods give the published prices?' },
  { id: 'option-speed', name: 'Pricing speed', question: 'How long does each method need to get close to the right price?' },
  { id: 'queue-position', name: 'Place in the queue', question: 'Is the front of the line worth more than the back, as a paper on real Nasdaq data found?' },
  { id: 'order-flow', name: 'Order flow', question: 'How much of a price move do incoming buyers and sellers explain?', unit: 'r-squared' },
  { id: 'fi-2010', name: 'Price-move model, public data', question: 'Do the models reach their published scores on the public FI-2010 data?', unit: 'f1' },
  { id: 'own-days', name: 'Price-move model, own days', question: 'Do the models still work on days that they never saw?', unit: 'f1' },
  { id: 'model-runner', name: 'Model in C++', question: 'Does the hand-written C++ make the same decisions as Python, and how fast?' },
  { id: 'database', name: 'Database race', question: 'Same questions, same machine: how fast are QuantBench, DuckDB and Polars?' },
  { id: 'compression', name: 'Compression', question: 'How small do the numbers get, and how fast are they unpacked?' },
  { id: 'recorder', name: 'Live recorder', question: 'Is any message lost when the recorder is killed in the middle of a run?' },
  { id: 'backtester', name: 'Backtester', question: 'Do hand-worked days come out right, and can it look into the future?' },
  { id: 'market-maker', name: 'Market maker', question: 'Does the strategy from the paper give the profit and the risk that the paper reports?' },
  { id: 'hedging', name: 'Hedging', question: 'Do four times as many trades halve the hedging error, as the rule says?' },
  { id: 'ask-the-tape', name: 'Ask the tape', question: 'How many of 100 questions does the language model turn into the right query?' },
  { id: 'research-assistant', name: 'Research assistant', question: 'Does it back a good idea and reject a bad one?' },
]

export type Status = Result['status']
export function tally(list: Result[]) {
  const n = { done: 0, missed: 0, not_run: 0 }
  for (const r of list) n[r.status]++
  return n
}
// Within reach of a published number, on the same test and the same data. Our own
// data cannot show that.
export const reached = (r: Result) => r.status === 'done' && !!r.published && !!r.reproduced
const plural = (n: number, one: string, many = `${one}s`) => `${n} ${n === 1 ? one : many}`

// One honest sentence for a suite.
export function summary(list: Result[]) {
  if (list.length === 0) return 'Being measured. Nothing to show yet.'
  const n = tally(list)
  const compared = list.filter(reached).length
  const alone = n.done - compared
  const text = [
    compared && `${plural(compared, 'result')} within the allowed distance of the published number`,
    alone && `${plural(alone, 'result')} measured on our own data`,
    n.missed && `${plural(n.missed, 'result')} missed`,
    n.not_run && `${n.not_run} not run`,
  ].filter(Boolean).join(', ')
  return `${text[0].toUpperCase()}${text.slice(1)}.`
}
