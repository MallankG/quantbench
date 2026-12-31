import { useEffect, useRef, useState } from 'react'
import { Play, TimerReset } from 'lucide-react'
import { Button } from '@/components/ui/button'
import { Table, TableBody, TableCell, TableHead, TableHeader, TableRow } from '@/components/ui/table'
import type { BacktestAnswer, BacktestInputs, FillRule, Strategy } from '@/api/types'
import { call, Refused } from '@/api/client'
import { useAnswer, useServer } from '@/api/useAnswer'
import { Bars } from '@/charts/Bars'
import { Plot } from '@/charts/Plot'
import { clockTicks } from '@/charts/scale'
import { clock, count, dollars, seconds, signed, took } from '@/lib/format'
import { linkTo } from '@/lib/pages'
import { useMarket } from '@/lib/useMarket'
import { PickField, SelectField, SliderField, Stat } from '../parts/fields'
import { anchor, Page, Panel, Section } from '../parts/Page'
import { MachinesLab } from '../parts/MachinesLab'
import { QueueLab } from '../parts/QueueLab'
import { Held, Source } from '../parts/Status'
import { Term } from '../parts/Term'

const strategies: { value: Strategy; name: string; text: string }[] = [
  { value: 'maker', name: 'Simple market maker', text: 'Offers to buy a little below the fair price and to sell a little above it. Moves its prices when it holds too much.' },
  { value: 'maker_ofi', name: 'Market maker with order flow', text: 'The same, but it leans up when more buyers arrive and down when more sellers arrive.' },
  { value: 'avellaneda_stoikov', name: 'Avellaneda and Stoikov (2008)', text: 'A market maker from a well-known paper. Its prices follow from a formula with the risk of holding stock in it.' },
]
const DELAYS = [0, 50, 100, 250, 500, 1000, 2500, 5000, 10_000, 50_000]
const COMPARED = [0, 100, 1000, 10_000, 50_000]
const delayText = (us: number) => (us === 0 ? 'none' : us < 1000 ? `${us} µs` : `${us / 1000} ms`)

function Result({ data }: { data: BacktestAnswer }) {
  const { summary: s, curve } = data
  const x = curve.map((p) => seconds(p.t))
  const shared = { x, label: 'Time', xText: (t: number) => clock(t), xTicks: clockTicks }
  return (
    <div className="grid gap-7">
      <p className="rounded-md bg-well px-4 py-3 text-sm text-muted-foreground"><strong className="font-semibold text-foreground">Not a promise and not advice.</strong> The market is made up, and past orders do not react to yours. This shows how the machine works and says nothing about real profit. On real Nasdaq days, with normal costs, none of these strategies showed a profit: <a className="underline underline-offset-4" href={linkTo('scores', 'market-maker')}>see the scores</a>.</p>
      <dl className="grid grid-cols-2 gap-x-6 gap-y-5 sm:grid-cols-3">
        <Stat label="Profit before costs" value={signed(s.pnl_before)} />
        <Stat label="Profit after costs" value={signed(s.pnl_after)} tone={s.pnl_after < 0 ? 'miss' : undefined} />
        <Stat label={<Term word="fill">Fills</Term>} value={count(s.fills)} note={`${count(s.shares)} shares`} />
        <Stat label={<>Largest <Term word="position">position</Term></>} value={count(s.max_position)} note="shares" />
        <Stat label="Orders refused" value={count(s.rejected)} note={<>by the <Term word="risk-gate">risk gate</Term> or the exchange</>} />
        <Stat label="Time in the engine" value={took(data.micros)} note={<span className="font-mono">{data.hash.slice(0, 12)}</span>} />
      </dl>
      {x.length > 1 && (
        <>
          <Plot {...shared} title="Profit through the day" zero yText={(v) => signed(v)} yTick={(v) => dollars(v, 0)} series={[
            { name: 'Before costs', color: 'var(--s2)', values: curve.map((p) => p.before) },
            { name: 'After costs', color: 'var(--s1)', values: curve.map((p) => p.after) },
          ]} />
          <Plot {...shared} title="Shares held" height={150} zero yText={count} yTick={count} series={[{ name: 'Position', color: 'var(--s1)', area: true, steps: true, values: curve.map((p) => p.position) }]} />
        </>
      )}
      {data.caveat && <p className="text-sm text-muted-foreground">{data.caveat}</p>}
      {data.fills.length > 0 && (
        <details className="text-sm">
          <summary className="inline-flex min-h-8 items-center text-muted-foreground underline decoration-dotted underline-offset-4 hover:text-foreground">The first {data.fills.length} fills</summary>
            <Table label="Fills" boxClassName="mt-2 max-h-72 rounded-md border">
              <TableHeader><TableRow><TableHead>Time</TableHead><TableHead>You</TableHead><TableHead className="text-right">Shares</TableHead><TableHead className="text-right">Price</TableHead><TableHead>Why it counts</TableHead></TableRow></TableHeader>
              <TableBody>
                {data.fills.map((f, i) => <TableRow key={i} className="num"><TableCell>{clock(seconds(f.t), true)}</TableCell><TableCell className={/^b/i.test(f.side) ? 'text-buy-text' : 'text-sell-text'}>{/^b/i.test(f.side) ? 'bought' : 'sold'}</TableCell><TableCell className="text-right">{count(f.qty)}</TableCell><TableCell className="text-right">{dollars(f.price)}</TableCell><TableCell className="text-muted-foreground">{f.cause ?? ''}</TableCell></TableRow>)}
              </TableBody>
            </Table>
        </details>
      )}
    </div>
  )
}

// The same test again with several delays: being slower should not help.
function Delays({ inputs }: { inputs: BacktestInputs }) {
  const { phase } = useServer()
  const [rows, setRows] = useState<{ us: number; profit: number }[]>([])
  const [state, setState] = useState<'idle' | 'busy' | 'failed'>('idle')
  const [refused, setRefused] = useState('')
  const running = useRef<AbortController>(undefined)
  const text = JSON.stringify({ ...inputs, latency_us: 0 })
  // Other settings, or another page: the rest of an old comparison must not arrive.
  useEffect(() => { setRows([]); setRefused(''); setState('idle'); return () => running.current?.abort() }, [text])
  const run = async () => {
    const mine = (running.current = new AbortController())
    setState('busy')
    setRefused('')
    setRows([])
    try {
      for (const us of COMPARED) {
        const a = await call<BacktestAnswer>({ path: '/backtest', body: { ...inputs, latency_us: us } }, mine.signal)
        if (mine.signal.aborted) return
        setRows((r) => [...r, { us, profit: a.summary.pnl_after }])
      }
      setState('idle')
    } catch (e) {
      if (mine.signal.aborted) return
      if (e instanceof Refused) { setRefused(e.message); setState('idle') } else setState('failed')
    }
  }
  return (
    <Panel>
      <div className="flex flex-wrap items-center justify-between gap-4">
        <div className="max-w-[58ch]"><h3 className="text-lg font-semibold">What does being slow cost?</h3><p className="mt-1 text-muted-foreground">The same test with five delays. A late order stands further back in the line, and it still offers a price that is already old. This made-up day is calm, so the difference is small. On <a className="underline underline-offset-4" href={linkTo('scores', 'market-maker')}>real days</a> it is large.</p></div>
        <Button variant="outline" className="max-sm:h-11" disabled={state === 'busy' || phase === 'down'} onClick={() => void run()}><TimerReset />{state === 'busy' ? 'Running' : 'Compare five delays'}</Button>
      </div>
      {rows.length > 0 && <div className="mt-6"><Bars label="Profit after costs for each delay" bars={rows.map((r) => ({ key: String(r.us), name: delayText(r.us), value: r.profit, text: signed(r.profit) }))} /></div>}
      {refused && <p className="mt-4 text-sm text-miss" role="alert">The engine refused this: {refused}</p>}
      {(state === 'failed' || phase === 'down') && <p className="mt-4 text-sm text-miss" role="status">This needs the live server, which does not answer right now.</p>}
    </Panel>
  )
}

export default function BacktestPage() {
  const market = useMarket()
  const [strategy, setStrategy] = useState<Strategy>('maker')
  const [delay, setDelay] = useState(2)
  const [fee, setFee] = useState(0.001)
  const [rule, setRule] = useState<FillRule>('queue')
  const [size, setSize] = useState(100)
  const [most, setMost] = useState(1000)
  const [answer, ask] = useAnswer<BacktestAnswer>(() => import('../recorded/backtest.json'))
  const inputs: BacktestInputs = { day: market.day, symbol: market.symbol, strategy, params: { quote_qty: size, max_position: most }, latency_us: DELAYS[delay], fee_per_share: fee, fill_rule: rule }

  return (
    <Page here={['backtest', 'risk']} title="Backtester" lead={<>A <Term word="backtest">backtest</Term> plays a past day again and lets a strategy take part. The hard question is: would your order really have traded? Many backtests just assume it. This one keeps your place in the line.</>}>
      <Section title="Your place in the line" text={<>This is the <Term word="queue-position">queue rule</Term>, the heart of the backtester. Step through it once and you know how it decides.</>}>
        <QueueLab />
      </Section>
      <Section id="run" title="Run a strategy" text={<>Pick a <Term word="market-maker">market maker</Term>, set its limits, and let it trade the made-up day. The C++ engine replays every message.</>}>
        <div className="grid items-start gap-6 lg:grid-cols-[21rem_minmax(0,1fr)]">
          <Panel className="lg:sticky lg:top-17">
            <div className="grid gap-5">
              <SelectField label="Strategy" value={strategy} choices={strategies} onChange={setStrategy} />
              <p className="-mt-3 text-sm text-muted-foreground">{strategies.find((s) => s.value === strategy)!.text}</p>
              <SelectField label="Stock" value={market.symbol} choices={market.symbols.map((s) => ({ value: s, name: s }))} onChange={market.setSymbol} />
              <SliderField label={<Term word="latency">Delay</Term>} name="Delay" min={0} max={DELAYS.length - 1} step={1} value={delay} text={delayText(DELAYS[delay])} hint="How long an order needs to reach the exchange" onChange={setDelay} />
              <SliderField label="Fee per share" name="Fee per share" min={-0.003} max={0.005} step={0.0005} value={fee} text={dollars(fee, 4)} hint={fee < 0 ? 'Below zero: the exchange pays you for waiting in the book' : 'Some exchanges pay you instead. Try a fee below zero.'} onChange={(v) => setFee(Math.round(v * 1e4) / 1e4)} />
              <SliderField label="Shares per order" name="Shares per order" min={10} max={500} step={10} value={size} text={count(size)} onChange={setSize} />
              <SliderField label="Most shares to hold" name="Most shares to hold" min={100} max={3000} step={100} value={most} text={count(most)} onChange={setMost} />
              <PickField label="Fill rule" name="Fill rule" value={rule} onChange={setRule} choices={[{ value: 'queue', name: 'Queue' }, { value: 'strict', name: 'Strict' }]} />
              <Button disabled={!market.day || answer.busy} className="max-sm:h-11" onClick={() => void ask({ path: '/backtest', body: inputs })}><Play />Run the day</Button>
            </div>
          </Panel>
          <Panel>
            <div className="mb-5 flex min-h-6 items-center justify-between gap-3"><h3 className="text-lg font-semibold">Result</h3><Source answer={answer} /></div>
            {answer.data || answer.busy || answer.refused ? <Held answer={answer} empty="h-96"><Result data={answer.data!} /></Held>
              : <p className="grid h-96 place-items-center rounded-md bg-well p-6 text-center text-muted-foreground">Press Run. The strategy then trades the whole made-up day.</p>}
          </Panel>
        </div>
        <div className="mt-6"><Delays inputs={inputs} /></div>
      </Section>
      <Section id="machines" title="Share the work, and lose a machine" text={<>Trying many settings on many days takes long, so several machines can share the backtests. One <Term word="coordinator">coordinator</Term> lends out the jobs. A machine that dies must not change the result, or lose any of it. This only pays off on large runs: for a small one, a single machine is quicker. {anchor('scores', 'distributed', 'See the numbers')}</>}>
        <MachinesLab />
      </Section>
      <Section title="How do we know that it is right?" text={<>Small days written by hand, where each fill can be checked on paper. A test that changes everything after 11:00 and checks that no earlier decision changes. A repeat of a published study on what the front of the line is worth. {anchor('scores', 'queue-position', 'See the numbers')}</>} />
    </Page>
  )
}
