import { readdirSync, readFileSync } from 'node:fs'
import { describe, expect, it } from 'vitest'
import { clock, dollars, figures, percent, seconds, short, took } from '@/lib/format'
import { payoff, treePrice } from '@/lib/option'
import { bitsFor, bitsOf, blockTimes, CLOSE, eventTimes, OPEN, pack, touches, unpack } from '@/lib/packing'
import { readHash } from '@/lib/pages'
import { inWords } from '@/lib/plan'
import { happen, emptyLine, lineAfter, sharesAhead, story, YOU } from '@/lib/queue'
import { answerIn, summary, suites, tally } from '@/lib/results'
import { refusedBy, type Order } from '@/lib/risk'
import { fingerprint, firstBreak, flatter } from '@/lib/trials'
import { valueText } from '@/lib/values'
import { clockTicks, linear, logarithmic, nearest, powersOfTen, range, ticks } from '@/charts/scale'
import { toPlan } from '../../src/parts/QueryBuilder'
import { pretty } from '../../src/parts/PlanView'
import { layoutFor, lengthOf, rounded, type Box } from '../../src/parts/layout'
import { example, journey, parts, wires, type PartId } from '../../src/parts/system'
import { place } from '../../src/parts/Guide'
import { answer } from '../mock/server'
import { fakeResults } from '../fixtures'
import trials from '../../src/recorded/trials.json'

describe('numbers and times as text', () => {
  it('keeps the figures that matter', () => {
    expect(figures(0.00012345, 3)).toBe('0.000123')
    expect(figures(4.4779, 4)).toBe('4.478')
    expect(figures(-12345.6, 3)).toBe('−12,346')
    expect(figures(0)).toBe('0')
  })
  it('writes money, percent and large numbers', () => {
    expect(dollars(-0.002, 4)).toBe('−$0.0020')
    expect(percent(0.2727, 2)).toBe('27.27%')
    expect(short(2_300_000)).toBe('2.3M')
    expect(short(9_500)).toBe('9,500')
  })
  it('picks the unit of a duration', () => {
    expect([0.21, 360, 41_800, 2_500_000].map(took)).toEqual(['210 ns', '360 µs', '41.8 ms', '2.5 s'])
  })
  it('reads both kinds of time', () => {
    expect(seconds('09:41:07')).toBe(34_867)
    expect(seconds(34_867_000_000_000)).toBe(34_867)
    expect(seconds('09:41:07.250')).toBe(34_867.25)
    expect(clock(34_867, true)).toBe('09:41:07')
  })
  it('puts the unit in the right place', () => {
    expect(valueText({ value: 4.478, error: null }, 'dollars')).toBe('$4.478')
    expect(valueText({ value: -0.0001 }, 'dollars', 2)).toBe('−$0.0001')
    expect(valueText({ value: 64.64, error: 1.2 }, 'percent')).toBe('64.6% ± 1.2')
    expect(valueText({ value: 100, error: 33, note: '2 of 2 reports. More.' }, 'percent')).toBe('2 of 2')
    expect(valueText({ value: 0.037022, error: 0.0103 }, 'ticks')).toBe('0.037 ± 0.010 ticks')
    expect(valueText({ value: 18 }, 'x')).toBe('18×')
  })
})

describe('chart scales', () => {
  it('goes there and back', () => {
    const s = linear([10, 20], [0, 100])
    expect(s(15)).toBe(50)
    expect(s.back(50)).toBe(15)
    const l = logarithmic([1, 1000], [0, 300])
    expect(l(10)).toBeCloseTo(100)
    expect(l.back(200)).toBeCloseTo(100)
  })
  it('chooses round ticks inside the range', () => {
    expect(ticks([0, 1], 5)).toEqual([0, 0.2, 0.4, 0.6, 0.8, 1])
    expect(powersOfTen([0.5, 2000])).toEqual([1, 10, 100, 1000])
    expect(clockTicks([OPEN, OPEN + 3600], 7).map((t) => clock(t))).toEqual(['09:30', '09:40', '09:50', '10:00', '10:10', '10:20', '10:30'])
  })
  it('survives odd data', () => {
    expect(range([])).toEqual([0, 1])
    expect(range([5, 5])[0]).toBeLessThan(5)
    expect(range([3, 9], true)[0]).toBe(0)
    expect(nearest([1, 2, 5, 9], 6)).toBe(2)
    expect(nearest([4], 100)).toBe(0)
  })
})

describe('the option tree behind the curve', () => {
  const put = { type: 'put', style: 'american', spot: 36, strike: 40, rate: 0.06, dividend: 0, vol: 0.2, years: 1 } as const
  it('matches published prices to a cent', () => {
    // Longstaff and Schwartz (2001), Table 1, and BENCHOP problem 1.
    expect(Math.abs(treePrice(put, 500) - 4.478)).toBeLessThan(0.012)
    expect(Math.abs(treePrice({ type: 'call', style: 'european', spot: 100, strike: 100, rate: 0.03, dividend: 0, vol: 0.15, years: 1 }, 500) - 7.485087593912603)).toBeLessThan(0.01)
  })
  it('is never worth less than using it now', () => {
    for (let spot = 20; spot <= 60; spot += 4) expect(treePrice({ ...put, spot })).toBeGreaterThanOrEqual(payoff(put, spot) - 1e-12)
  })
})

describe('packing', () => {
  it('gives the same numbers back', () => {
    for (const u of [0, 0.3, 0.7, 1]) expect(unpack(pack(eventTimes(u)))).toEqual(eventTimes(u))
  })
  it('needs more bits when events come in bursts', () => {
    expect(pack(eventTimes(1)).bits).toBeGreaterThan(pack(eventTimes(0)).bits)
    expect(pack(eventTimes(1)).bits).toBeLessThan(64)
  })
  it('counts and shows bits', () => {
    expect([0, 1, 7, 8].map(bitsFor)).toEqual([0, 1, 3, 4])
    expect(bitsOf(5, 4)).toEqual([0, 1, 0, 1])
    expect(bitsOf(34_867_000_120_000, 64).reduce((n, b) => n * 2n + BigInt(b), 0n)).toBe(34_867_000_120_000n)
  })
  it('cuts the day into blocks without a gap', () => {
    const b = blockTimes(14)
    expect(b).toHaveLength(14)
    expect([b[0].from, b[13].to]).toEqual([OPEN, CLOSE])
    b.slice(1).forEach((x, i) => expect(x.from).toBe(b[i].to))
    expect(b.filter((x) => touches(x, b[3].from, b[3].to))).toEqual([b[3]])
  })
})

describe('the queue rule', () => {
  it('fills you when a later order trades, not before', () => {
    expect(lineAfter(5, 'queue').filled).toBeNull()
    expect(lineAfter(6, 'queue').filled).toBe('queue')
  })
  it('makes the strict rule wait for a worse price', () => {
    expect(lineAfter(6, 'strict').filled).toBeNull()
    expect(lineAfter(7, 'strict').filled).toBe('through')
  })
  it('counts the shares ahead', () => {
    expect(story.map((_, i) => sharesAhead(lineAfter(i + 1, 'queue')))).toEqual([600, 600, 500, 300, 0, 0, 0])
  })
  it('does not fill you when an earlier order trades', () => {
    let line = happen(emptyLine, { kind: 'join', who: 'A', shares: 100 }, 'queue')
    line = happen(line, { kind: 'join', who: YOU, shares: 100 }, 'queue')
    expect(happen(line, { kind: 'trade', who: 'A', shares: 100 }, 'queue').filled).toBeNull()
  })
})

describe('the risk gate', () => {
  const fine: Order = { buy: true, shares: 500, away: 0.1, held: 0, burst: 1, killed: false }
  it('lets a normal order pass, and each limit stops one', () => {
    expect(refusedBy(fine)).toBeNull()
    expect(refusedBy({ ...fine, killed: true })).toBe('kill')
    expect(refusedBy({ ...fine, shares: 1001 })).toBe('size')
    expect(refusedBy({ ...fine, held: 1600 })).toBe('position')
    expect(refusedBy({ ...fine, away: -2.01 })).toBe('price')
    expect(refusedBy({ ...fine, burst: 101 })).toBe('pace')
  })
  it('allows an order that makes the position smaller', () => {
    expect(refusedBy({ ...fine, buy: false, held: 2000, shares: 1000 })).toBeNull()
  })
  it('takes the limits as still fine', () => {
    expect(refusedBy({ ...fine, shares: 1000, held: 1000, away: 2, burst: 100 })).toBeNull()
  })
})

describe('query plans', () => {
  const draft = { table: 'quotes', measures: [{ fn: 'avg', col: 'spread' }], group: 'bucket:1m', filter: null, order: 'desc', limit: 10 }
  it('builds the plan of the contract', () => {
    expect(toPlan(draft, '2026-01-05', 'ACME', '09:30', '10:00')).toEqual({
      table: 'quotes', day: '2026-01-05', symbol: 'ACME', from: '09:30', to: '10:00',
      select: [{ fn: 'avg', col: 'spread', as: 'avg_spread' }], group_by: ['bucket:1m'], order_by: [{ col: 'avg_spread', dir: 'desc' }], limit: 10,
    })
  })
  it('never asks for the same column twice', () => {
    expect(toPlan({ ...draft, measures: [...draft.measures, ...draft.measures] }, 'd', 's', '09:30', '10:00').select).toHaveLength(1)
  })
  it('says in words what a plan does', () => {
    expect(inWords(toPlan(draft, 'd', 'ACME', '09:30', '10:00'))).toBe('Read the best prices of ACME from 09:30 to 10:00. For each minute, work out: average spread. Sort by avg_spread, highest first and show the first 10.')
  })
  it('prints JSON that means the same', () => {
    const plan = toPlan(draft, 'd', 'ACME', '09:30', '10:00')
    expect(JSON.parse(pretty(plan))).toEqual(plan)
  })
})

describe('the system diagram', () => {
  it('shows a real ITCH message', () => {
    expect(example).toHaveLength(36)
    expect(String.fromCharCode(example[0], example[19])).toBe('AB') // Add Order, Buy
    expect(example.slice(20, 24)).toEqual([0, 0, 0, 100])
    expect(example.slice(32).reduce((n, b) => n * 256 + b, 0)).toBe(426_100)
    expect(example.slice(5, 11).reduce((n, b) => n * 256 + b, 0)).toBe(34_867_000_000_000)
  })
  it('follows wires that exist', () => {
    for (const s of journey) if (s.from) expect(wires).toContainEqual([s.from, s.part])
    expect(journey.map((s) => s.part)).toEqual(expect.arrayContaining(Object.keys(parts)))
    for (const s of journey) expect(s.engineer).not.toBe('')
  })
  it('keeps all boxes on the page and apart, at every width', () => {
    for (let width = 296; width <= 1400; width += 24) {
      const map = layoutFor(width)
      const boxes = Object.entries(map.boxes) as [PartId, Box][]
      for (const [a, x] of boxes) {
        expect(x.x).toBeGreaterThanOrEqual(-0.01)
        expect(x.x + x.w).toBeLessThanOrEqual(width + 0.01)
        expect(x.y + x.h).toBeLessThanOrEqual(map.height)
        for (const [b, y] of boxes) if (a < b) expect(x.x + x.w <= y.x || y.x + y.w <= x.x || x.y + x.h <= y.y || y.y + y.h <= x.y).toBe(true)
      }
      for (const [from, to] of wires) {
        const path = map.route(from, to)
        const on = (b: Box, [x, y]: [number, number]) => x >= b.x - 0.01 && x <= b.x + b.w + 0.01 && y >= b.y - 0.01 && y <= b.y + b.h + 0.01
        expect(on(map.boxes[from], path[0]) && on(map.boxes[to], path[path.length - 1])).toBe(true)
        expect(lengthOf(path)).toBeGreaterThan(20)
        expect(rounded(path)).not.toContain('NaN')
      }
    }
  })
})

describe('the guide card', () => {
  it('always stays on the screen', () => {
    for (const [vw, vh] of [[360, 640], [390, 844], [800, 600], [1440, 900]])
      for (const spot of [null, { left: 10, right: vw - 10, top: 80, bottom: vh - 10 }, { left: 700, right: 900, top: 300, bottom: 340 }]) {
        const w = Math.min(384, vw - 24)
        const p = place(spot, w, 200, vw, vh)
        expect(p.left).toBeGreaterThanOrEqual(0)
        expect(p.left + w).toBeLessThanOrEqual(vw)
        expect(p.top).toBeGreaterThanOrEqual(0)
        expect(p.top + 200).toBeLessThanOrEqual(vh)
      }
  })
})

describe('the trial log', () => {
  it('holds together, and shows a change', async () => {
    expect(await firstBreak(trials.lines)).toBeNull()
    const changed = trials.lines.map((l, i) => (i === 1 ? flatter(l) : l))
    expect(changed[1]).not.toBe(trials.lines[1])
    expect(JSON.parse(changed[1]).result.improvement.mean).toBeGreaterThan(0)
    expect(await firstBreak(changed)).toBe(3)
  })
  it('uses the same fingerprint as the Python log: SHA-256 of the line with its line end', async () => {
    expect(await fingerprint('')).toBe('01ba4719c80b6fe911b091a7c05124b64eeece964e09c058ef8f9805daca546b')
  })
})

describe('scores', () => {
  const of = (suite: string) => summary(fakeResults.filter((r) => r.suite === suite))
  it('answers the questions of the AI page from the numbers', () => {
    expect(answerIn('ask-the-tape')).toMatch(/^\d+ of 100 answers were right\./)
    expect(answerIn('own-days')).toMatch(/^(Yes|No)\./)
    expect(answerIn('research-assistant')).toMatch(/^It judged \d of 6 /)
    expect(answerIn('ask-the-tape', [])).toContain('Being measured')
  })
  it('says plainly what was missed and what was not run', () => {
    expect(of('option-prices')).toBe('1 result within the allowed distance of the published number, 1 result missed.')
    expect(of('queue-position')).toBe('2 results measured on our own data, 1 not run.')
    expect(summary([])).toContain('Being measured')
    expect(tally(fakeResults)).toEqual({ done: 5, missed: 2, not_run: 1 })
  })
  it('knows every suite that scripts/check_results.py allows', () => {
    const allowed = /SUITES = \{([^}]*)\}/.exec(readFileSync('../scripts/check_results.py', 'utf8'))![1].match(/[a-z0-9-]+(?=")/g)!
    expect(suites.map((s) => s.id).sort()).toEqual([...allowed].sort())
  })
})

describe('addresses', () => {
  it('reads the page and the section', () => {
    expect(readHash('#/ai/fence')).toEqual({ page: 'ai', section: 'fence' })
    expect(readHash('')).toEqual({ page: 'home', section: '' })
    expect(readHash('#/nonsense')).toEqual({ page: 'home', section: '' })
  })
})

describe('recorded examples', () => {
  const load = (f: string) => JSON.parse(readFileSync(`src/recorded/${f}`, 'utf8'))
  it('say where they come from and what they answer', () => {
    for (const f of readdirSync('src/recorded')) {
      const r = load(f)
      expect(typeof r.sample, f).toBe('boolean')
      expect(r.recorded, f).toMatch(/^\d{4}-\d{2}-\d{2}$/)
      if (f === 'trials.json' || f === 'cluster.json') continue // each has tests of its own
      expect(r.request.path, f).toMatch(/^\//)
      expect(r.answer, f).toBeTruthy()
      if (!r.sample) expect(r.commit, f).not.toBe('')
    }
  })
  it('have the shape that the mock and the contract have', () => {
    const { request } = load('price.json')
    const fresh = answer('POST', `/api${request.path}`, request.body) as object
    expect(Object.keys(load('price.json').answer).sort()).toEqual(Object.keys(fresh).sort())
  })
})
