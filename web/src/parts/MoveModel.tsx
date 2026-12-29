import { useState } from 'react'
import { ArrowRight } from 'lucide-react'
import type { PredictAnswer } from '@/api/types'
import { useLive } from '@/api/useAnswer'
import { Bars } from '@/charts/Bars'
import { clock, percent, seconds, took } from '@/lib/format'
import { useDayTimes, type Market } from '@/lib/useMarket'
import { cn } from '@/lib/utils'
import { SelectField, SliderField } from './fields'
import { Panel } from './Page'
import { Held, Source } from './Status'

// The stocks that engine/models/demo.qbm was trained on.
const LEARNED = ['ACME', 'BOLT', 'CRUX']

type Look = 'grid' | 'even' | 'row' | 'column' | 'less' | 'three'
const layers: { name: string; look: Look; text: string }[] = [
  { name: 'The last moments', look: 'grid', text: 'The order book at many moments in a row. Each row is one moment. Each column is one fact about it: a price or a number of shares.' },
  { name: 'Same scale', look: 'even', text: 'Prices are large and changes are small. This layer puts everything on the same scale, once along time and once along the facts, so that no column shouts louder than the others.' },
  { name: 'Mix the facts', look: 'row', text: 'Look at one moment and combine its facts. Many buyers and few sellers means something else than many of both.' },
  { name: 'Mix the times', look: 'column', text: 'Look at one fact and combine its moments. Is the number of buyers growing or shrinking? These two mixing layers take turns two times in the small model below, and three times in the paper.' },
  { name: 'Narrow it down', look: 'less', text: 'Fewer and fewer numbers, until only the ones that matter for the answer are left.' },
  { name: 'Three chances', look: 'three', text: 'How likely is it that the price goes down, stays, or goes up? The three add up to 100%.' },
]

// A small picture of what the numbers look like in this layer.
function Cells({ look, on }: { look: Look; on: boolean }) {
  const rows = look === 'less' ? 3 : look === 'three' ? 1 : 7
  const columns = look === 'less' ? 4 : look === 'three' ? 3 : 7
  const left = (7 - columns) * 5
  const top = (7 - rows) * 5
  return (
    <svg viewBox="0 0 70 70" className="mx-auto size-16" aria-hidden="true">
      {Array.from({ length: rows * columns }, (_, i) => {
        const [r, c] = [Math.floor(i / columns), i % columns]
        const strong = look === 'row' ? r === 3 : look === 'column' ? c === 4 : look === 'less' || look === 'three'
        const uneven = look === 'grid' ? 0.15 + 0.75 * Math.abs(Math.sin(r * 1.7 + c * c * 2.3)) : 0.4
        return <rect key={i} x={left + c * 10 + 1} y={top + r * 10 + 1} width="8" height="8" rx="0.5" fill={on && strong ? 'var(--signal)' : 'var(--s1)'} opacity={strong ? 1 : look === 'row' || look === 'column' ? 0.22 : uneven} />
      })}
    </svg>
  )
}

export function MoveModel({ market }: { market: Market }) {
  const [layer, setLayer] = useState(0)
  const times = useDayTimes(market)
  const from = seconds(times[0]) + 60
  const to = seconds(times[times.length - 1]) - 60
  const [picked, setPicked] = useState(0)
  const at = Math.min(to, Math.max(from, picked || from + 600))
  const [answer] = useLive<PredictAnswer>(market.day ? { path: '/predict', body: { day: market.day, symbol: market.symbol, time: clock(at, true) } } : null, () => import('../recorded/predict.json'))
  const p = answer.data?.probs
  const shown = (answer.request?.body as { symbol?: string } | undefined)?.symbol // the stock of the answer on show
  return (
    <div className="grid gap-6">
      <Panel>
        <h3 className="font-semibold">Inside the network, called MLPLOB</h3>
        <div role="group" aria-label="Layers of the network" className="mt-4 grid grid-cols-3 gap-1.5 md:grid-cols-6">
          {layers.map((l, i) => (
            <button key={l.name} type="button" aria-pressed={layer === i} onClick={() => setLayer(i)}
              className={cn('relative rounded-md border bg-well px-1.5 pt-3 pb-2.5 text-center text-sm font-medium transition-colors hover:border-primary focus-visible:outline-2 focus-visible:outline-offset-1 focus-visible:outline-ring', layer === i && 'border-primary bg-card outline-1 -outline-offset-2 outline-primary')}>
              <Cells look={l.look} on={layer === i} />
              <span className="mt-2 block leading-tight">{l.name}</span>
              {i > 0 && <ArrowRight aria-hidden="true" className="absolute top-9 -left-3 z-10 size-4 rounded-sm bg-card text-muted-foreground max-md:hidden" />}
            </button>
          ))}
        </div>
        <p className="mt-4 max-w-[70ch] md:min-h-12" aria-live="polite">{layers[layer].text}</p>
      </Panel>
      <Panel>
        <div className="grid items-start gap-x-10 gap-y-6 md:grid-cols-[17rem_1fr]">
          <div className="grid gap-5">
            <SelectField label="Stock" value={market.symbol} choices={market.symbols.map((s) => ({ value: s, name: s }))} onChange={market.setSymbol} />
            <SliderField label="Moment" name="Moment" min={from} max={to} step={10} value={at} text={clock(at, true)} onChange={setPicked} />
          </div>
          <div>
            <div className="mb-4 flex min-h-6 items-center justify-between gap-3"><h3 className="font-semibold">What comes next?</h3><Source answer={answer} /></div>
            <Held answer={answer} empty="h-28">
              {p && (
                <>
                  <Bars label="Chance of each move" max={1} bars={[
                    { key: 'up', name: 'Price goes up', value: p.up, text: percent(p.up, 1), color: 'var(--buy)' },
                    { key: 'flat', name: 'Stays', value: p.flat, text: percent(p.flat, 1), color: 'var(--wire)' },
                    { key: 'down', name: 'Price goes down', value: p.down, text: percent(p.down, 1), color: 'var(--sell)' },
                  ]} />
                  <p className="mt-4 text-sm text-muted-foreground">Worked out in {took(answer.data!.micros)} by the C++ code. {answer.data!.caveat}{shown && !LEARNED.includes(shown) && ` It learned from ${LEARNED.slice(0, -1).join(', ')} and ${LEARNED.at(-1)} only, so it never saw ${shown} before.`}</p>
                </>
              )}
            </Held>
          </div>
        </div>
      </Panel>
    </div>
  )
}
