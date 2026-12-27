import { useMemo, useState } from 'react'
import type { Candle, Health } from '@/api/types'
import { useLive } from '@/api/useAnswer'
import { clock, seconds } from './format'

// Which made-up days and stocks the server has, and the ones that are chosen.
export function useMarket() {
  const [health] = useLive<Health>({ path: '/health' }, () => import('../recorded/health.json'))
  const [day, setDay] = useState('')
  const [symbol, setSymbol] = useState('')
  const days = health.data?.days ?? []
  const symbols = health.data?.symbols ?? []
  return {
    health, days, symbols, setDay, setSymbol,
    day: days.includes(day) ? day : (days[0] ?? ''),
    symbol: symbols.includes(symbol) ? symbol : (symbols[0] ?? ''),
  }
}
export type Market = ReturnType<typeof useMarket>

// Clock times to choose from while the market is open: every five minutes of a
// short day, every half hour of a long one.
export function useDayTimes(market: Market) {
  const [candles] = useLive<Candle[]>(market.day ? { path: `/candles?day=${market.day}&symbol=${market.symbol}&bucket=5m` } : null, () => import('../recorded/candles.json'))
  return useMemo(() => {
    const t = (candles.data ?? []).map((c) => seconds(c.t))
    if (t.length < 2) return ['09:30', '10:00']
    const from = Math.max(t[0], 9.5 * 3600)
    const to = Math.ceil((t[t.length - 1] + 60) / 300) * 300
    const step = to - from > 2 * 3600 ? 1800 : 300
    const out = []
    for (let s = Math.ceil(from / step) * step; s < to; s += step) out.push(clock(s))
    return [...out, clock(to)]
  }, [candles.data])
}
