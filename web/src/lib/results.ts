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
// One row for each stock, question or delay, and a dot for each series.
export interface Dots {
  id: string; suite: string; kind: 'dots'; title: string
  x: { label: string; unit?: string; log?: boolean }
  rows: string[]
  series: { name: string; values: ([value: number, error?: number] | null)[] }[]
  note?: string
}
export type Chart = Curve | Dots
export const results = data.results as Result[]
export const curves = data.curves as unknown as Chart[]

// The order in which they appear on the scores page.
// `top` names the tests that say the most. The first one is in the short table on
// top of the page.
export const suites: { id: string; name: string; question: string; unit?: Word; top?: string[] }[] = [
  { id: 'option-prices', name: 'Option prices', question: 'Do the pricing methods give the published prices?', top: ['ls-grid-36-20-1', 'ls-grid-40-20-1', 'ls-grid-44-40-2', 'benchop-call-price-100', 'benchop-put-100'] },
  { id: 'option-speed', name: 'Pricing speed', question: 'How long does each method need to get close to the right price?', top: ['time-to-goal-tree-lr-put', 'time-to-goal-grid-put', 'closest-lsm-put', 'time-to-goal-monte-carlo-call', 'batch-price-simd', 'batch-vol-simd'] },
  { id: 'queue-position', name: 'Place in the queue', question: 'Is the front of the line worth more than the back, as a paper on real Nasdaq data found?', top: ['queue-front-minus-back-all', 'queue-fill-back-BAC', 'queue-fill-back-CSCO', 'queue-fill-back-F', 'queue-fill-back-INTC', 'queue-fill-back-PFE'] },
  { id: 'order-flow', name: 'Order flow', question: 'How much of a price move do incoming buyers and sellers explain?', unit: 'r-squared', top: ['ofi-1m-best-out'] },
  { id: 'fi-2010', name: 'Price-move model, public data', question: 'Do the models reach their published scores on the public FI-2010 data?', unit: 'f1', top: ['fi2010-mlplob-10', 'fi2010-deeplob-average', 'fi2010-mlplob-20', 'fi2010-mlplob-50', 'fi2010-mlplob-100', 'fi2010-mlplob-small-10', 'fi2010-logistic-10'] },
  { id: 'own-days', name: 'Price-move model, own days', question: 'Do the models still work on days that they never saw?', unit: 'f1', top: ['own-days-verdict'] },
  { id: 'model-runner', name: 'Model in C++', question: 'Does the hand-written C++ make the same decisions as Python, and how fast?', top: ['model-runner-same-decision', 'model-runner-memory', 'model-runner-small-cpp-avx-512-p50', 'model-runner-small-pytorch-p50', 'model-runner-small-pytorch-compiled-p50', 'model-runner-paper-cpp-avx-512-p50', 'model-runner-paper-pytorch-compiled-p50'] },
  { id: 'database', name: 'Database race', question: 'Same questions, same machine: how fast are QuantBench, DuckDB and Polars?', top: ['q07-quantbench-1t', 'q07-duckdb-1t', 'q07-polars-1t', 'engine-fast-1t', 'engine-simple-1t', 'q11-quantbench-1t', 'q11-duckdb-1t', 'nyse-taq-sample'] },
  { id: 'compression', name: 'Compression', question: 'How small do the numbers get, and how fast are they unpacked?', top: ['size-events', 'size-day', 'lemire-boytsov-unpack', 'race-all-ours-bits', 'race-all-simdfastpfor-bits', 'race-all-ours-unpack', 'race-all-simdfastpfor-unpack', 'file-gzip'] },
  { id: 'recorder', name: 'Live recorder', question: 'Is any message lost when the recorder is killed in the middle of a run?', top: ['recorder-lost', 'recorder-kills', 'recorder-throughput', 'recorder-queue-p99', 'recorder-exchange-p99'] },
  { id: 'backtester', name: 'Backtester', question: 'How fast does it replay a day? That it is right is checked by tests in the code: days worked out by hand, and no look into the future.', top: ['backtest-maker'] },
  { id: 'distributed', name: 'Several machines', question: 'Do many workers give the same answers as one, also when they are killed, and how much faster is it?', top: ['distributed-chaos', 'distributed-speedup-ours-4', 'distributed-full-alone', 'distributed-full-ours', 'distributed-three-machines', 'distributed-speed-ours', 'distributed-speed-ray-actors', 'distributed-small-ours', 'distributed-small-alone'] },
  { id: 'market-maker', name: 'Market maker', question: 'Does the strategy from the paper give the profit and the risk that the paper reports?', top: ['maker-paper-t1-inventory-profit', 'maker-paper-t1-inventory-profit-sd', 'maker-paper-t1-symmetric-profit', 'maker-paper-t1-symmetric-profit-sd', 'maker-real-avellaneda_stoikov-queue-after', 'maker-real-maker-queue-after', 'maker-real-maker_ofi-queue-after'] },
  { id: 'hedging', name: 'Hedging', question: 'Do four times as many trades halve the hedging error, as the rule says?', top: ['hedge-four-times-the-trades'] },
  { id: 'ask-the-tape', name: 'Ask the tape', question: 'How many of 100 questions does the language model turn into the right query?', top: ['ask-right'] },
  { id: 'research-assistant', name: 'Research assistant', question: 'Does it back a good idea and reject a bad one?', top: ['research-assistant-bad', 'research-assistant-good', 'research-assistant-fake'] },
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

// The answer to the question of a suite in plain words, for the AI page. The words
// follow the numbers, so a new run cannot leave an old claim behind.
export function answerIn(suite: string, list: Result[] = results): string {
  const find = (id: string) => list.find((r) => r.id === id)
  const share = (r?: Result) => r?.own?.note?.match(/^(\d+) of (\d+)/)?.slice(1).map(Number)
  if (suite === 'ask-the-tape') {
    const s = share(find('ask-right'))
    if (s) return `${s[0]} of ${s[1]} answers were right. We wrote the questions ourselves, so this is no public test.`
  }
  if (suite === 'own-days') {
    const v = find('own-days-verdict')?.own
    const costs = ['own-days-cost-network', 'own-days-cost-line'].map((id) => find(id)?.own?.value)
    if (v && costs.every((c) => c !== undefined)) {
      const none = costs.every((c) => c! < 0) ? ' After costs, neither earned anything.' : ''
      return v.value ? `Yes. It did better than a straight line on both days.${none}` : `No. A simple straight line did better, so the network was dropped.${none}`
    }
  }
  if (suite === 'research-assistant') {
    const s = ['good', 'bad', 'fake'].map((k) => share(find(`research-assistant-${k}`)))
    if (s.every(Boolean)) return `It judged ${s.reduce((n, x) => n + x![0], 0)} of ${s.reduce((n, x) => n + x![1], 0)} test markets right.`
  }
  return summary(list.filter((r) => r.suite === suite))
}
