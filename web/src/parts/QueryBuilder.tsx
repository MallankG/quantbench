import { useEffect, useRef, useState } from 'react'
import { Play, Plus, X } from 'lucide-react'
import { Button } from '@/components/ui/button'
import type { Condition, Plan, QueryAnswer } from '@/api/types'
import { useAnswer } from '@/api/useAnswer'
import type { Market } from '@/lib/useMarket'
import { functions, inWords, tables } from '@/lib/plan'
import { AnswerView } from './Answer'
import { PlanView } from './PlanView'
import { SelectField, type Choice } from './fields'
import { Held, Source } from './Status'
import { cn } from '@/lib/utils'

export interface Draft { table: string; measures: { fn: string; col: string }[]; group: string; filter: Condition | null; order: string; limit: number }

const presets: { name: string; draft: Draft }[] = [
  { name: 'Widest spread', draft: { table: 'quotes', measures: [{ fn: 'avg', col: 'spread' }], group: 'bucket:1m', filter: null, order: 'desc', limit: 10 } },
  { name: 'Shares per minute', draft: { table: 'trades', measures: [{ fn: 'sum', col: 'qty' }], group: 'bucket:1m', filter: null, order: 'time', limit: 500 } },
  { name: 'Buyers or sellers?', draft: { table: 'trades', measures: [{ fn: 'sum', col: 'qty' }, { fn: 'count', col: '' }], group: 'aggressor', filter: null, order: 'desc', limit: 10 } },
  { name: 'Only big trades', draft: { table: 'trades', measures: [{ fn: 'count', col: '' }, { fn: 'vwap', col: '' }], group: 'bucket:5m', filter: { col: 'qty', op: '>=', value: 300 }, order: 'time', limit: 500 } },
]
const alias = (m: { fn: string; col: string }) => (m.col ? `${m.fn}_${m.col}` : m.fn)

export function toPlan(d: Draft, day: string, symbol: string, from: string, to: string): Plan {
  const time = d.group.startsWith('bucket:')
  const measures = d.measures.filter((m, i) => d.measures.findIndex((n) => alias(n) === alias(m)) === i) // no column twice
  const plan: Plan = { table: d.table, day, symbol, from, to, select: measures.map((m) => ({ fn: m.fn, ...(m.col && { col: m.col }), as: alias(m) })) }
  if (d.filter) plan.where = [d.filter]
  if (d.group) plan.group_by = [d.group]
  if (d.group && !(time && d.order === 'time')) plan.order_by = [{ col: alias(d.measures[0]), dir: d.order === 'asc' ? 'asc' : 'desc' }]
  if (d.group) plan.limit = d.limit
  return plan
}

export function QueryBuilder({ market, times }: { market: Market; times: string[] }) {
  const [draft, setDraft] = useState<Draft>(presets[0].draft)
  const [span, setSpan] = useState<[string, string] | null>(null)
  const [answer, ask] = useAnswer<QueryAnswer>(() => import('../recorded/query.json'))
  const change = (part: Partial<Draft>) => setDraft((d) => ({ ...d, ...part }))
  const from = span && times.includes(span[0]) ? span[0] : times[0]
  const to = span && times.includes(span[1]) ? span[1] : times[times.length - 1]
  const plan = toPlan(draft, market.day, market.symbol, from, to)
  const run = (d: Draft) => void ask({ path: '/query', body: toPlan(d, market.day, market.symbol, from, to) })
  // The first question runs by itself, so that nobody starts with an empty page.
  const started = useRef(false)
  const ready = !!market.day && times.length > 2
  useEffect(() => {
    if (!ready || started.current) return
    started.current = true
    run(draft)
  })
  const columns = tables[draft.table].columns
  const numbers = columns.filter((c) => !c.group)
  const groups: Choice[] = [
    { value: '', name: 'All in one' }, { value: 'bucket:1m', name: 'Every minute' }, { value: 'bucket:5m', name: 'Every 5 min' },
    ...columns.filter((c) => c.group).map((c) => ({ value: c.name, name: `By ${c.name}` })),
  ]
  const fns = Object.keys(functions).filter((f) => (f === 'vwap' ? draft.table === 'trades' : f === 'twavg' ? draft.table === 'quotes' : true))
  const setMeasure = (i: number, m: { fn: string; col: string }) => {
    const plain = m.fn === 'count' || m.fn === 'vwap'
    change({ measures: draft.measures.map((old, j) => (j === i ? { fn: m.fn, col: plain ? '' : m.col || numbers[0].name } : old)) })
  }
  const time = draft.group.startsWith('bucket:')

  return (
    <div className="grid items-start gap-6 lg:grid-cols-[minmax(0,1fr)_minmax(0,1.15fr)]">
      <div id="builder" className="min-w-0 scroll-mt-20 rounded-lg border bg-card p-4 sm:p-6">
        <div className="mb-6">
          <p className="mb-2 text-sm font-medium">Start from a question</p>
          <div className="flex flex-wrap gap-2">
            {presets.map((p) => {
              const on = JSON.stringify(p.draft) === JSON.stringify(draft)
              return <Button key={p.name} size="sm" variant={on ? 'secondary' : 'outline'} aria-pressed={on} className={cn('rounded-full max-sm:h-10', on && 'ring-1 ring-primary')} onClick={() => { setDraft(p.draft); if (market.day) run(p.draft) }}>{p.name}</Button>
            })}
          </div>
        </div>
        <div className="grid grid-cols-2 gap-4">
          <SelectField label="Read" value={draft.table} choices={Object.keys(tables).map((t) => ({ value: t, name: t }))}
            onChange={(table) => change({ table, measures: [{ fn: 'count', col: '' }], group: time ? draft.group : '', filter: null })} />
          <SelectField label="Stock" value={market.symbol} choices={market.symbols.map((s) => ({ value: s, name: s }))} onChange={market.setSymbol} />
          <p className="-mt-2 text-xs text-muted-foreground col-span-2">{draft.table[0].toUpperCase() + draft.table.slice(1)}: {tables[draft.table].words.split(': ').at(-1)}.</p>
          <SelectField label="From" value={from} choices={times.slice(0, -1).map((t) => ({ value: t, name: t }))} onChange={(t) => setSpan([t, t < to ? to : times[times.length - 1]])} />
          <SelectField label="Until" value={to} choices={times.filter((t) => t > from).map((t) => ({ value: t, name: t }))} onChange={(t) => setSpan([from, t])} />
          <fieldset className="grid gap-2 col-span-2">
            <legend className="mb-1.5 text-sm font-medium">Work out</legend>
            {draft.measures.map((m, i) => (
              <div key={i} className="flex gap-2 max-sm:flex-wrap">
                <SelectField hidden className="flex-1 max-sm:basis-full" label="What to work out" value={m.fn} choices={fns.map((f) => ({ value: f, name: functions[f] }))} onChange={(fn) => setMeasure(i, { ...m, fn })} />
                {m.col && <SelectField hidden className="flex-1" label="Of which column" value={m.col} choices={numbers.map((c) => ({ value: c.name, name: c.name }))} onChange={(col) => setMeasure(i, { ...m, col })} />}
                {draft.measures.length > 1 && <Button variant="ghost" size="icon" className="max-sm:size-11" aria-label="Remove this line" onClick={() => change({ measures: draft.measures.filter((_, j) => j !== i) })}><X /></Button>}
              </div>
            ))}
            {draft.measures.length < 3 && <Button variant="ghost" size="sm" className="justify-self-start text-primary max-sm:h-10" onClick={() => change({ measures: [...draft.measures, { fn: 'max', col: numbers[0].name }] })}><Plus />One more</Button>}
          </fieldset>
          <SelectField label="Split it up" value={draft.group} choices={groups} onChange={(group) => change({ group, order: group.startsWith('bucket:') ? draft.order : draft.order === 'time' ? 'desc' : draft.order })} />
          <SelectField label="Sort" value={draft.order} choices={[...(time ? [{ value: 'time', name: 'By time' }] : []), { value: 'desc', name: 'Highest first' }, { value: 'asc', name: 'Lowest first' }]} onChange={(order) => change({ order, limit: order === 'time' ? 500 : 10 })} />
          {draft.filter ? (
            <fieldset className="col-span-2">
              <legend className="mb-1.5 text-sm font-medium">Only rows where</legend>
              <div className="flex flex-wrap gap-2">
                <SelectField hidden className="flex-[2] max-sm:basis-full" label="Column" value={draft.filter.col} choices={numbers.map((c) => ({ value: c.name, name: c.name }))} onChange={(col) => change({ filter: { ...draft.filter!, col } })} />
                <SelectField hidden className="flex-1" label="Comparison" value={draft.filter.op} choices={(['>', '>=', '<', '<=', '='] as const).map((o) => ({ value: o, name: o }))} onChange={(op) => change({ filter: { ...draft.filter!, op } })} />
                <input type="number" aria-label="Value" step="any" value={draft.filter.value as number /* as text, React would undo "0." while it is typed */} onChange={(e) => change({ filter: { ...draft.filter!, value: Number(e.target.value) } })}
                  className="num h-9 w-24 min-w-0 rounded-md border border-input bg-card px-3 text-sm outline-none focus-visible:ring-[3px] focus-visible:ring-ring/50 max-sm:h-11 max-sm:text-base" />
                <Button variant="ghost" size="icon" className="max-sm:size-11" aria-label="Remove the condition" onClick={() => change({ filter: null })}><X /></Button>
              </div>
            </fieldset>
          ) : (
            <Button variant="ghost" size="sm" className="justify-self-start text-primary col-span-2 max-sm:h-10" onClick={() => change({ filter: { col: numbers[0].name, op: '>', value: numbers[0].money ? 0.01 : 100 } })}><Plus />A condition</Button>
          )}
        </div>
        <p className="mt-6 border-t pt-5 text-[15px]" aria-live="polite">{inWords(plan)}</p>
        <Button className="mt-4 w-full max-sm:h-11" disabled={!market.day || answer.busy} onClick={() => run(draft)}><Play />Run</Button>
        <details open={innerWidth >= 640} className="mt-3 text-sm">
          <summary className="inline-flex min-h-9 items-center text-muted-foreground underline decoration-dotted underline-offset-4 hover:text-foreground">The plan that the engine gets</summary>
          <div className="mt-2"><PlanView plan={plan} /></div>
        </details>
      </div>
      <div className="min-w-0 rounded-lg border bg-card p-4 sm:p-6 lg:sticky lg:top-20">
        <div className="mb-5 flex min-h-6 items-center justify-between gap-3"><h3 className="font-semibold">Answer</h3><Source answer={answer} /></div>
        {answer.data || answer.busy || answer.refused ? <Held answer={answer} empty="h-80"><AnswerView answer={answer.data!} /></Held>
          : <p className="grid h-80 place-items-center rounded-md bg-well p-6 text-center text-muted-foreground">Press Run. You get the answer, and what it took to find it.</p>}
      </div>
    </div>
  )
}
