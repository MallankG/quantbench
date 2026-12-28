import { useMemo, useState } from 'react'
import type { Method, OptionInputs, PriceAnswer, VolAnswer } from '@/api/types'
import { useLive } from '@/api/useAnswer'
import { Plot } from '@/charts/Plot'
import { Table, TableBody, TableCell, TableHead, TableHeader, TableRow } from '@/components/ui/table'
import { dollars, figures, fixed, percent, took } from '@/lib/format'
import { cn } from '@/lib/utils'
import { payoff, treePrice } from '@/lib/option'
import { PickField, SliderField } from '../parts/fields'
import { HedgeLab } from '../parts/HedgeLab'
import { anchor, Page, Panel, Section } from '../parts/Page'
import { Held, Source } from '../parts/Status'
import { Term } from '../parts/Term'

const words: Record<string, string> = {
  black: 'One direct calculation.', tree: 'The price goes up or down in small steps. Then work back from the end.',
  finite: 'Fill a grid of stock prices and times, from the last day back to today.', monte: 'Simulate many random paths and take the average.',
  longstaff: 'Simulate, and learn at each step whether waiting is worth more.',
}
const inWords = (name: string) => Object.entries(words).find(([k]) => name.toLowerCase().includes(k))?.[1] ?? ''
const referenceOf = (a: PriceAnswer) => (typeof a.reference === 'number' ? a.reference : (a.reference?.price ?? null))

// Each method as a dot with its error range around the best answer we have.
function Methods({ data }: { data: PriceAnswer }) {
  const best = referenceOf(data)
  const from = best ?? data.methods[0].price
  const far = Math.max(...data.methods.filter((m) => m.error !== null).map((m) => Math.abs(m.price - from) + m.error!), 1e-9)
  // A method that answers another question can be far away: it stays at the edge.
  const at = (v: number) => `${50 + Math.min(1, Math.max(-1, (v - from) / far)) * 46}%`
  return (
    <>
      {best !== null && <p className="mb-4 text-[15px]">Best answer we have: <strong className="num text-xl font-semibold">{dollars(best, 4)}</strong></p>}
      <ul className="grid divide-y border-y">
        {data.methods.map((m) => (
          <li key={m.name} className="grid grid-cols-[1fr_auto] items-center gap-x-6 gap-y-2 py-3.5 xl:grid-cols-[13.5rem_1fr_6rem_5rem]">
            <div className="max-xl:order-1"><p className="font-semibold">{m.name}</p><p className="text-xs text-muted-foreground max-xl:hidden">{inWords(m.name)}</p></div>
            <div aria-hidden="true" className="relative h-6 max-xl:order-3 max-xl:col-span-2">
              <span className="absolute inset-x-0 top-1/2 h-px bg-border" />
              <span className="absolute inset-y-0 left-1/2 w-px bg-input" />
              {m.error !== null && m.error > 0 && <span className="absolute top-1/2 h-1 -translate-y-1/2 rounded-[1px] bg-s1/35 transition-all duration-300" style={{ left: at(m.price - m.error), right: `calc(100% - ${at(m.price + m.error)})` }} />}
              <span className={cn('absolute top-1/2 size-3 -translate-1/2 rounded-full border-2 transition-all duration-300', m.error === null ? 'border-s1 bg-card' : 'border-card bg-s1')} style={{ left: at(m.price) }} />
            </div>
            <div className="num text-right max-xl:order-2"><p className="font-semibold">{dollars(m.price, 4)}</p><p className="text-xs text-muted-foreground">{m.error === null ? 'other question' : m.error === 0 ? 'exact' : `± ${figures(m.error, 2)}`}</p></div>
            <p className="num text-right text-sm text-muted-foreground max-xl:order-4 max-xl:col-span-2 max-xl:-mt-1 max-xl:text-left">{took(m.micros)}</p>
            {m.note && <p className="text-xs text-muted-foreground max-xl:order-5 max-xl:col-span-2 xl:col-span-4">{m.note}</p>}
          </li>
        ))}
      </ul>
      <p className="mt-3 text-xs text-muted-foreground">The dot is the price, the bar around it is how far off it may be. The line in the middle is the best answer. An empty dot stands for a price that is off the scale, because that method answers another question.</p>
    </>
  )
}

const greek = (list: Method[], key: 'delta' | 'gamma' | 'vega' | 'theta', american: boolean) =>
  list.find((m) => typeof m[key] === 'number' && !(american && /black/i.test(m.name)))?.[key] ?? null

function Greeks({ data, inputs }: { data: PriceAnswer; inputs: OptionInputs }) {
  const g = (key: Parameters<typeof greek>[1]) => greek(data.methods, key, inputs.style === 'american')
  const [delta, gamma, vega, theta] = [g('delta'), g('gamma'), g('vega'), g('theta')]
  const cents = (x: number) => `${fixed(Math.abs(x) * 100, 1)} cents`
  const moves = (x: number) => (x >= 0 ? 'gains' : 'loses')
  const cards = [
    delta !== null && { name: 'delta' as const, value: fixed(delta, 3), text: `If the stock goes up by one dollar, this option ${moves(delta)} about ${cents(delta)}. To cancel that out, ${delta >= 0 ? 'sell' : 'buy'} ${fixed(Math.abs(delta) * 100, 0)} shares for every 100 options you hold.` },
    gamma !== null && { name: 'gamma' as const, value: fixed(gamma, 4), text: `If the stock goes up by one dollar, delta itself grows by ${fixed(gamma, 3)}. The larger it is, the more often a hedge must be adjusted.` },
    vega !== null && { name: 'vega' as const, value: fixed(vega / 100, 4), text: `If volatility goes up by one point, say from 20% to 21%, this option ${moves(vega)} about ${cents(vega / 100)}.` },
    theta !== null && { name: 'theta' as const, value: fixed(theta / 365, 4), text: `If a day passes and nothing else happens, this option ${moves(theta)} about ${cents(theta / 365)}.` },
  ].filter((c) => c !== false)
  return (
    <dl className="divide-y rounded-md border bg-card">
      {cards.map((c) => (
        <div key={c.name} className="grid grid-cols-[1fr_auto] items-baseline gap-x-8 gap-y-1 px-4 py-3 sm:px-5 md:grid-cols-[7rem_7rem_minmax(0,1fr)]">
          <dt className="font-medium"><Term word={c.name} /></dt>
          <dd className="num text-right text-xl font-semibold">{c.value}</dd>
          <dd className="max-w-[80ch] text-[15px] text-muted-foreground max-md:col-span-2">{c.text}</dd>
        </div>
      ))}
    </dl>
  )
}

function Implied({ inputs, fair }: { inputs: OptionInputs; fair: number }) {
  const [factor, setFactor] = useState(1.2)
  const market = Math.max(0.01, Math.round(fair * factor * 100) / 100)
  const { vol: _, ...rest } = inputs
  const [answer] = useLive<VolAnswer>({ path: '/implied-vol', body: { ...rest, price: market } }, () => import('../recorded/implied-vol.json'), 400)
  const steps = answer.data?.iterations ?? []
  return (
    <Panel id="implied">
      <div className="mb-6 grid items-end gap-x-8 gap-y-4 sm:grid-cols-[minmax(0,22rem)_1fr]">
        <SliderField label="Price in the market" name="Price in the market" min={0.5} max={2} step={0.01} value={factor} text={dollars(market)} hint={`Your settings above say ${dollars(fair)}`} onChange={setFactor} />
        <div className="sm:justify-self-end"><Source answer={answer} /></div>
      </div>
      <Held answer={answer} empty="h-56">
        {answer.data && (
          <div className="grid gap-x-10 gap-y-6 md:grid-cols-[1fr_1.4fr]">
            <div>
              <p className="text-sm text-muted-foreground">This price fits a volatility of</p>
              <p className="mt-1 num text-4xl leading-none font-semibold">{percent(answer.data.vol, 2)}</p>
              <p className="mt-4 text-[15px] text-muted-foreground">Newton's method follows the slope of the price and is there after a few guesses. When the slope is too flat to trust, the engine halves the range that is left. That is slower but cannot get lost.</p>
            </div>
            <Table label="Every guess">
              <TableHeader><TableRow><TableHead>Guess</TableHead><TableHead className="text-right">Volatility</TableHead><TableHead className="text-right max-sm:hidden">Gives a price of</TableHead><TableHead className="text-right">Still off by</TableHead><TableHead>How</TableHead></TableRow></TableHeader>
              <TableBody>
                {steps.map((s, i) => (
                  <TableRow key={i} className="num">
                    <TableCell>{i + 1}</TableCell><TableCell className="text-right font-semibold">{percent(s.vol, 3)}</TableCell><TableCell className="text-right max-sm:hidden">{dollars(s.price, 5)}</TableCell>
                    <TableCell className="text-right">{dollars(Math.abs(s.price - (answer.request!.body as { price: number }).price), 5)}</TableCell>
                    <TableCell className="text-muted-foreground">{s.step === 'bisect' ? 'halving' : s.step === 'start' ? 'first guess' : 'slope'}</TableCell>
                  </TableRow>
                ))}
              </TableBody>
            </Table>
          </div>
        )}
      </Held>
    </Panel>
  )
}

export default function OptionsPage() {
  const [o, setO] = useState<OptionInputs>({ type: 'put', style: 'american', spot: 36, strike: 40, rate: 0.06, dividend: 0, vol: 0.2, years: 1 })
  const set = (part: Partial<OptionInputs>) => setO((old) => ({ ...old, ...part }))
  const [answer] = useLive<PriceAnswer>({ path: '/price', body: o }, () => import('../recorded/price.json'))
  const curve = useMemo(() => {
    const x = Array.from({ length: 41 }, (_, i) => o.strike * (0.5 + i / 40))
    return { x, now: x.map((spot) => treePrice({ ...o, spot })), end: x.map((s) => payoff(o, s)) }
  }, [o.type, o.style, o.strike, o.rate, o.dividend, o.vol, o.years])
  const fair = useMemo(() => treePrice(o), [o])
  return (
    <Page here={['options']} title="Options pricer" lead={<>An <Term word="option" /> is the right, but not the duty, to buy or sell a stock at a fixed price until a set date. What is such a right worth today? Here are up to five ways to find out.</>}>
      <Section title="Price one yourself" text={<>The settings start with an example from a paper by Longstaff and Schwartz (2001): a <Term word="put">put</Term> on a stock at $36 with a <Term word="strike">strike</Term> of $40.</>}>
        <div className="grid items-start gap-6 lg:grid-cols-[21rem_minmax(0,1fr)]">
          <Panel className="lg:sticky lg:top-17">
            <div className="grid gap-4">
              <PickField label={<Term word="put">Put or call</Term>} name="Put or call" value={o.type} onChange={(type) => set({ type })} choices={[{ value: 'put', name: 'Put' }, { value: 'call', name: 'Call' }]} />
              <PickField label="When can it be used?" name="Style" value={o.style} onChange={(style) => set({ style })} choices={[{ value: 'american', name: 'Any day' }, { value: 'european', name: 'Last day' }]} />
              <SliderField label="Stock price today" name="Stock price today" min={10} max={80} step={0.5} value={o.spot} text={dollars(o.spot)} onChange={(spot) => set({ spot })} />
              <SliderField label={<Term word="strike">Strike</Term>} name="Strike" min={10} max={80} step={0.5} value={o.strike} text={dollars(o.strike)} onChange={(strike) => set({ strike })} />
              <SliderField label={<Term word="volatility">Volatility</Term>} name="Volatility" min={0.05} max={1} step={0.01} value={o.vol} text={percent(o.vol)} onChange={(vol) => set({ vol })} />
              <SliderField label="Time left" name="Time left" min={0.05} max={3} step={0.05} value={o.years} text={o.years < 1 ? `${fixed(o.years * 12, 1)} months` : `${figures(o.years, 3)} ${o.years === 1 ? 'year' : 'years'}`} onChange={(years) => set({ years })} />
              <SliderField label="Interest rate" name="Interest rate" min={0} max={0.12} step={0.0025} value={o.rate} text={percent(o.rate, 2)} onChange={(rate) => set({ rate })} />
              <SliderField label="Dividend" name="Dividend" min={0} max={0.1} step={0.0025} value={o.dividend} text={percent(o.dividend, 2)} onChange={(dividend) => set({ dividend })} />
            </div>
          </Panel>
          <div className="grid min-w-0 gap-6">
            <Panel id="methods">
              <div className="mb-5 flex min-h-6 items-center justify-between gap-3"><h3 className="text-lg font-semibold">Method by method</h3><Source answer={answer} /></div>
              <Held answer={answer} empty="h-96">{answer.data && <Methods data={answer.data} />}</Held>
            </Panel>
            <Panel>
              <Plot title="What it is worth at each stock price" label="Stock at" x={curve.x} xText={(v) => dollars(v, 0)} yText={(v) => dollars(v)} yTick={(v) => dollars(v, 0)} zero marks={[{ x: Math.min(Math.max(o.spot, curve.x[0]), curve.x[40]), name: 'today' }]}
                series={[{ name: 'Today', color: 'var(--s1)', values: curve.now }, { name: 'On the last day', color: 'var(--s2)', values: curve.end }]} />
              <p className="mt-2 text-xs text-muted-foreground">Drawn in your browser with a small tree of 200 steps. The table above comes from the C++ engine.</p>
            </Panel>
          </div>
        </div>
      </Section>
      <Section title="What if something changes?" text={<>Prices never stand still, so traders watch four numbers. They are called the <Term word="greeks">Greeks</Term>.</>}>
        <Held answer={answer} quiet empty="h-40">{answer.data && <Greeks data={answer.data} inputs={answer.request!.body as OptionInputs} />}</Held>
      </Section>
      <Section id="vol" title="Turn it around" text={<>In the market the price is known, and the volatility is not. Which volatility makes the model give exactly this price? That number is the <Term word="implied-vol">implied volatility</Term>.</>}>
        <Implied inputs={o} fair={fair} />
      </Section>
      <Section id="lab" title="The hedging lab" text={<>You sold an option and do not want to bet on the stock. So you hold some of the stock, just enough that both cancel out. This is <Term word="hedging" />. The right amount changes all the time. How often should you adjust?</>}>
        <HedgeLab />
      </Section>
      <Section title="How do we know that it is right?" text={<>The methods are compared with 20 published prices from the Longstaff and Schwartz paper, with a public set of test problems called BENCHOP, and with QuantLib, a well-known free library. {anchor('scores', 'option-prices', 'See the numbers')}</>} />
    </Page>
  )
}
