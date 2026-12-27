// The shapes that cross the border to the C++ server: docs/CONTRACTS.md, sections 3, 4 and 6.

export type Cell = number | string | null
export interface Condition { col: string; op: '=' | '!=' | '<' | '<=' | '>' | '>=' | 'in'; value: Cell | Cell[] }
export interface Measure { fn: string; col?: string; as?: string }
export interface Plan {
  table: string
  day: string | string[]
  symbol: string | string[]
  from?: string
  to?: string
  where?: Condition[]
  asof?: { table: string; cols: string[] }
  group_by?: string[]
  select: (string | Measure)[]
  order_by?: { col: string; dir: 'asc' | 'desc' }[]
  limit?: number
}
export interface QueryAnswer {
  columns: { name: string; type: string }[]
  rows: Cell[][]
  stats: { rows_scanned: number; rows_matched: number; blocks_read: number; blocks_skipped: number; micros: number; threads: number }
  plan: Plan
  notes: string[]
}

export interface Health { ok: boolean; version?: string; commit?: string; data?: string; days?: string[]; symbols?: string[]; uptime_s?: number }
export interface Question { id: string; question: string; plan: Plan; note?: string }

export type Level = [price: number, qty: number, orders: number]
export interface Book { ts: number | string; bids: Level[]; asks: Level[]; trading: boolean; last_trade: { price: number; qty: number } | number | null }
export interface Candle { t: number | string; o: number; h: number; l: number; c: number; v: number }

export interface OptionInputs {
  type: 'put' | 'call'
  style: 'american' | 'european'
  spot: number; strike: number; rate: number; dividend: number; vol: number; years: number
  steps?: number; paths?: number
}
export interface Method {
  name: string; price: number; error: number | null; micros: number
  delta: number | null; gamma: number | null; vega: number | null; theta: number | null
  note?: string
}
export interface PriceAnswer { methods: Method[]; reference: number | { name?: string; price: number } | null }
export interface VolStep { vol: number; price: number; step: 'start' | 'newton' | 'bisect' }
export interface VolAnswer { vol: number; iterations: VolStep[] }

export type Strategy = 'maker' | 'maker_ofi' | 'avellaneda_stoikov'
export type FillRule = 'queue' | 'strict'
export interface BacktestInputs {
  day: string; symbol: string; strategy: Strategy; params: Record<string, number>
  latency_us: number; fee_per_share: number; fill_rule: FillRule
}
export interface CurvePoint { t: number | string; before: number; after: number; position: number; mid: number }
export interface Fill { t: number | string; side: string; price: number; qty: number; cause?: string }
export interface BacktestAnswer {
  summary: { pnl_before: number; pnl_after: number; fills: number; shares: number; max_position: number; rejected: number; fees?: number; blocked_by_risk?: Record<string, number> }
  curve: CurvePoint[]; fills: Fill[]; hash: string; micros: number; caveat: string
}

export interface HedgeInputs { source: 'simulated' | 'tape'; rebalances: number[]; cost_per_share: number; paths: number; day?: string; symbol?: string; minutes?: number }
export interface HedgePoint { rebalances: number; error: number; cost: number; error_se: number | null }
// `error` and `cost` are in percent of the option's price at the start.
export interface HedgeAnswer { points: HedgePoint[]; unit?: string; caveat: string }
export interface PredictInputs { day: string; symbol: string; time: string }
export interface PredictAnswer { probs: { down: number; flat: number; up: number }; micros: number; caveat: string }

export interface Published { value: number; error: number | null; source: string; url: string }
export interface Ours { value: number; error: number | null; note?: string }
export interface Result {
  id: string; suite: string; name: string; metric: string; unit: string
  better: 'lower' | 'higher' | 'match' | 'none'
  published: Published | null; reproduced: Ours | null; own: Ours | null
  status: 'done' | 'missed' | 'not_run'
  why: string
  run: { machine: string; data: string; code: string; settings: string; date: string } | null
}
