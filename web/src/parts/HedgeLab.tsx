import { useState } from 'react'
import type { HedgeAnswer, HedgeInputs } from '@/api/types'
import { useLive } from '@/api/useAnswer'
import { Plot } from '@/charts/Plot'
import { dollars, fixed } from '@/lib/format'
import { useMarket } from '@/lib/useMarket'
import { PickField, SliderField } from './fields'
import { Panel } from './Page'
import { Held, Source } from './Status'
import { Term } from './Term'

// The server answers in percent of the option's price at the start.
const share = (digits: number) => (v: number) => `${fixed(v, digits)}%`
const REBALANCES = [5, 10, 21, 42, 84, 168]

export function HedgeLab() {
  const [source, setSource] = useState<HedgeInputs['source']>('simulated')
  const [cost, setCost] = useState(0.005)
  const { day, symbol } = useMarket()
  // The made-up day is only half an hour long, so its options live for two minutes each.
  const tape = source === 'tape' ? { day, symbol, minutes: 2 } : {}
  const body: HedgeInputs = { source, rebalances: REBALANCES, cost_per_share: cost, paths: 2000, ...tape }
  const [answer] = useLive<HedgeAnswer>(source === 'tape' && !day ? null : { path: '/hedge', body }, () => import('../recorded/hedge.json'), 400)
  const points = answer.data?.points ?? []
  const x = points.map((p) => p.rebalances)
  return (
    <Panel id="hedge">
      <div className="mb-6 grid items-end gap-x-8 gap-y-4 md:grid-cols-[auto_minmax(0,18rem)_1fr]">
        <PickField label="Stock prices" name="Stock prices" value={source} onChange={setSource} choices={[{ value: 'simulated', name: 'Simulated' }, { value: 'tape', name: 'From the made-up day' }]} />
        <SliderField label="Cost per share" name="Cost per share" min={0} max={0.03} step={0.001} value={cost} text={dollars(cost, 3)} onChange={setCost} />
        <div className="md:justify-self-end"><Source answer={answer} /></div>
      </div>
      <Held answer={answer} empty="h-72">
        {points.length > 0 && (
          <div className="grid gap-x-10 gap-y-8 md:grid-cols-2">
            <Plot title="Risk that is left" note="in percent of the option's price. 4 times the trades should halve it" label="Rebalances" logX logY x={x} xText={(v) => String(v)} yText={share(1)} yTick={share(0)}
              series={[
                { name: 'Measured', color: 'var(--s1)', dots: true, values: points.map((p) => p.error), errors: points.map((p) => 1.96 * (p.error_se ?? 0)) },
                { name: 'Expected', color: 'var(--muted-foreground)', dash: true, values: x.map((n) => points[0].error * Math.sqrt(x[0] / n)) },
              ]} />
            <Plot title="Cost of trading" note="in percent of the option's price. Grows with every trade" label="Rebalances" logX zero x={x} xText={(v) => String(v)} yText={share(2)} yTick={share(1)}
              series={[{ name: 'Cost', color: 'var(--s2)', dots: true, values: points.map((p) => p.cost) }]} />
          </div>
        )}
        {answer.data?.caveat && <p className="mt-5 text-sm text-muted-foreground">{answer.data.caveat}</p>}
      </Held>
      {source === 'tape' && <p className="mt-5 text-sm text-muted-foreground">One option after another on {symbol}, each with a life of two minutes. That is only about a dozen, so expect a crooked line.</p>}
      <p className="mt-5 max-w-[70ch] text-[15px]">The two pictures pull in opposite directions. <Term word="rebalance">Rebalancing</Term> often keeps the risk small, but every trade costs money. Traders have to choose a point between the two.</p>
    </Panel>
  )
}
