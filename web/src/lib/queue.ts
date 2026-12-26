// The queue rule on one price level, as the backtester applies it. Everybody
// here wants to buy at the same price, and whoever came first trades first.
import type { FillRule } from '@/api/types'

export interface Waiting { name: string; shares: number; arrival: number }
export type Happening =
  | { kind: 'join'; who: string; shares: number }
  | { kind: 'cancel'; who: string }
  | { kind: 'trade'; who: string; shares: number } // a seller trades with this real order
  | { kind: 'through'; shares: number } // a trade at a worse price than this one
export interface Line { orders: Waiting[]; next: number; you: Waiting | null; filled: 'queue' | 'through' | null }

export const YOU = 'You'
export const emptyLine: Line = { orders: [], next: 1, you: null, filled: null }

export function happen(line: Line, h: Happening, rule: FillRule): Line {
  const drop = (who: string, shares: number) =>
    line.orders.map((o) => (o.name === who ? { ...o, shares: o.shares - shares } : o)).filter((o) => o.shares > 0)
  switch (h.kind) {
    case 'join': {
      const order = { name: h.who, shares: h.shares, arrival: line.next }
      return h.who === YOU
        ? { ...line, you: order, next: line.next + 1 }
        : { ...line, orders: [...line.orders, order], next: line.next + 1 }
    }
    case 'cancel':
      return { ...line, orders: line.orders.filter((o) => o.name !== h.who) }
    case 'trade': {
      const hit = line.orders.find((o) => o.name === h.who)
      const youFirst = rule === 'queue' && !line.filled && line.you && hit && hit.arrival > line.you.arrival
      return { ...line, orders: drop(h.who, h.shares), filled: youFirst ? 'queue' : line.filled }
    }
    case 'through':
      return { ...line, orders: [], filled: line.filled ?? (line.you ? 'through' : null) }
  }
}
export const sharesAhead = (line: Line) => (line.you ? line.orders.filter((o) => o.arrival < line.you!.arrival).reduce((n, o) => n + o.shares, 0) : 0)

export const story: { h: Happening; title: string; text: string }[] = [
  { h: { kind: 'join', who: YOU, shares: 100 }, title: 'You join the line', text: 'You want to buy 100 shares at $42.61. Others had the same idea before you, so you stand behind them.' },
  { h: { kind: 'join', who: 'D', shares: 200 }, title: 'Someone comes after you', text: 'D wants the same price. D stands behind you and changes nothing for you.' },
  { h: { kind: 'cancel', who: 'B' }, title: 'Someone gives up', text: 'B cancels. You move forward without any trade. A backtester that only sees totals cannot know if this was in front of you or behind you.' },
  { h: { kind: 'trade', who: 'A', shares: 200 }, title: 'A seller arrives', text: '200 shares are sold at your price. A was first and gets them.' },
  { h: { kind: 'trade', who: 'C', shares: 300 }, title: 'Another seller', text: 'C gets 300 shares. Nobody is in front of you any more.' },
  { h: { kind: 'trade', who: 'D', shares: 100 }, title: 'Now it counts', text: 'On the real day, D got these 100 shares, because you were not there. But you came before D. With you in the line, they would have been yours.' },
  { h: { kind: 'through', shares: 500 }, title: 'The price falls through', text: 'Somebody sells at $42.60, below your price. Whoever still waited at $42.61 must have traded by now. This is the only proof that the strict rule accepts.' },
]
const start = (['A', 'B', 'C'] as const).reduce((line, who, i) => happen(line, { kind: 'join', who, shares: [200, 100, 300][i] }, 'queue'), emptyLine)
export const lineAfter = (steps: number, rule: FillRule) => story.slice(0, steps).reduce((line, s) => happen(line, s.h, rule), start)
