import { useState } from 'react'
import type { Book, Candle } from '@/api/types'
import { useLive } from '@/api/useAnswer'
import { Candles } from '@/charts/Candles'
import { clock, dayName, seconds } from '@/lib/format'
import { useDayTimes, useMarket, type Market } from '@/lib/useMarket'
import { SelectField } from '../parts/fields'
import { Ladder } from '../parts/Ladder'
import { Page, Panel, Section } from '../parts/Page'
import { QueryBuilder } from '../parts/QueryBuilder'
import { Held, Source } from '../parts/Status'
import { PackLab, SkipLab } from '../parts/StorageLab'
import { Term } from '../parts/Term'

const buckets = [{ value: '10s', name: '10 seconds' }, { value: '30s', name: '30 seconds' }, { value: '1m', name: '1 minute' }, { value: '5m', name: '5 minutes' }, { value: '15m', name: '15 minutes' }]

function Day({ market }: { market: Market }) {
  const [bucket, setBucket] = useState('1m')
  const [picked, setPicked] = useState<number | null>(null)
  const query = `day=${market.day}&symbol=${market.symbol}`
  const [candles] = useLive<Candle[]>(market.day ? { path: `/candles?${query}&bucket=${bucket}` } : null, () => import('../recorded/candles.json'))
  const list = candles.data ?? []
  // A recording is about its own stock, whatever is chosen in the menu.
  const shown = new URLSearchParams(candles.request?.path.split('?')[1]).get('symbol') ?? market.symbol
  const times = list.map((c) => seconds(c.t))
  const at = picked !== null && picked >= times[0] && picked <= times[times.length - 1] ? picked : (times[Math.floor(times.length / 3)] ?? 0)
  const [book] = useLive<Book>(at ? { path: `/book?${query}&time=${clock(at, true)}&levels=6` } : null, () => import('../recorded/book.json'))
  return (
    <Panel>
      <div className="mb-6 flex flex-wrap items-end gap-4 max-sm:gap-x-3">
        {market.days.length > 1 && <SelectField className="w-44 max-sm:w-full" label="Day" value={market.day} choices={market.days.map((d) => ({ value: d, name: dayName(d) }))} onChange={market.setDay} />}
        <SelectField className="w-32 max-sm:flex-1" label="Stock" value={market.symbol} choices={market.symbols.map((s) => ({ value: s, name: s }))} onChange={market.setSymbol} />
        <SelectField className="w-36 max-sm:flex-1" label="One candle is" value={bucket} choices={buckets} onChange={setBucket} />
        <div className="ml-auto max-sm:ml-0 max-sm:w-full"><Source answer={candles} /></div>
      </div>
      <div className="grid gap-x-10 gap-y-8 lg:grid-cols-[minmax(0,1fr)_19rem]">
        <Held answer={candles} empty="h-[430px]"><Candles title={`${shown}, price through the day`} candles={list} at={at} onPick={setPicked} /></Held>
        <Held answer={book} quiet empty="h-[430px]">{book.data && <Ladder book={book.data} />}</Held>
      </div>
    </Panel>
  )
}

export default function DatabasePage() {
  const market = useMarket()
  const times = useDayTimes(market)
  return (
    <Page here={['database', 'query']} title="Tick database" lead={<>A <Term word="tick">tick</Term> is one market event: an order, a cancel or a trade. A busy stock has millions of them a day. This database keeps them all, small enough to store and quick enough to search.</>}>
      <Section title="Look around in a made-up day" text="Pick a moment on the price chart. The database puts the order book of that moment together again, out of every event before it.">
        <Day market={market} />
      </Section>
      <Section id="query" title="Ask it a question" text={<>Choose from the menus. Your choice becomes a small plan, the engine checks it, and then it runs. A name that does not exist is refused, never guessed.</>}>
        <QueryBuilder market={market} times={times} />
      </Section>
      <Section title="Why it is fast" text={<>Two ideas do most of the work: do not read what you do not need, and make the rest small. The engine then unpacks many numbers at once, with <Term word="simd">SIMD</Term> instructions. Both pictures work out their numbers here on the page. They show the idea, not a measurement.</>}>
        <div className="grid gap-6 lg:grid-cols-2"><SkipLab /><PackLab /></div>
      </Section>
    </Page>
  )
}
