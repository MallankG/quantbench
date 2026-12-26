// Clearly fake results, for tests and for looking at the scores page before
// real ones exist. They never reach the site.
import type { Result } from '../src/api/types'
import type { Curve } from '../src/lib/results'

const run = { machine: 'Fake machine for tests', data: 'Fake data', code: 'fake123', settings: 'fake settings, seed 1', date: '2026-01-01' }
const source = { source: 'Fake source for tests', url: 'https://example.com/paper' }
const make = (r: Partial<Result> & Pick<Result, 'id' | 'suite' | 'name'>): Result => ({ metric: 'price', unit: 'dollars', better: 'match', published: null, reproduced: null, own: null, status: 'done', why: '', run, ...r })

export const fakeResults: Result[] = [
  make({ id: 'fake-put-1', suite: 'option-prices', name: 'Fake: put, stock 36, volatility 20%, 1 year', published: { value: 4.478, error: null, ...source }, reproduced: { value: 4.4779, error: null, note: 'grid, 2,000 x 2,000' } }),
  make({ id: 'fake-put-2', suite: 'option-prices', name: 'Fake: put, stock 38, volatility 40%, 2 years', published: { value: 8.508, error: null, ...source }, reproduced: { value: 8.61, error: 0.02, note: 'simulation' }, status: 'missed', why: 'It is 0.10 dollars away and 0.03 is allowed. More paths did not help.' }),
  make({ id: 'fake-queue-back', suite: 'queue-position', name: 'Fake: BAC, back of the line', metric: 'value of an order', unit: 'ticks', better: 'none', published: { value: 0.14, error: null, ...source }, own: { value: 0.09, error: 0.06, note: 'eight days' } }),
  make({ id: 'fake-queue-front', suite: 'queue-position', name: 'Fake: BAC, front of the line', metric: 'value of an order', unit: 'ticks', better: 'none', published: { value: 0.31, error: null, ...source }, own: { value: 0.27, error: 0.05, note: 'eight days' } }),
  make({ id: 'fake-queue-formula', suite: 'queue-position', name: 'Fake: the formula, back of the line', metric: 'value of an order', unit: 'ticks', published: { value: 0.14, error: null, ...source }, status: 'not_run', why: 'The paper does not print one of its inputs.', run: null }),
  make({ id: 'fake-deeplob', suite: 'fi-2010', name: 'Fake: DeepLOB, 10 events ahead', metric: 'F1 score', unit: '', better: 'higher', published: { value: 71.1, error: null, ...source }, reproduced: { value: 66.2, error: 1.4 }, status: 'missed', why: 'It is 4.9 points lower. The run had less time to train than the paper.' }),
  make({ id: 'fake-mlplob', suite: 'fi-2010', name: 'Fake: MLPLOB, 10 events ahead', metric: 'F1 score', unit: '', better: 'higher', published: { value: 81.64, error: null, ...source }, reproduced: { value: 80.9, error: 0.8 } }),
  make({ id: 'fake-scan', suite: 'database', name: 'Fake: highest price of a day', metric: 'time', unit: 'ms', better: 'lower', own: { value: 1.84, error: 0.1 } }),
]
export const fakeCurves: Curve[] = [
  { id: 'fake-speed', suite: 'option-prices', title: 'Fake: time against error', x: { label: 'Time', unit: 'µs', log: true }, y: { label: 'Error', unit: 'dollars', log: true }, note: 'one dot for each number of steps',
    series: [{ name: 'Binomial tree', points: [[4, 0.04], [30, 0.009], [210, 0.002], [1500, 0.0006]] }, { name: 'Finite differences', points: [[20, 0.02], [110, 0.003], [800, 0.0004], [5200, 0.00006]] }, { name: 'Simulation', points: [[900, 0.05], [9000, 0.016], [90_000, 0.005]] }] },
]
