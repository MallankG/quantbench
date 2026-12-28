import { useState } from 'react'
import { Bot, Check, CircleSlash, Landmark, Minus, X } from 'lucide-react'
import { Switch } from '@/components/ui/switch'
import { count, dollars } from '@/lib/format'
import { checks, limits, refusedBy, type Check as CheckId, type Order } from '@/lib/risk'
import { cn } from '@/lib/utils'
import { SliderField } from './fields'
import { Panel } from './Page'

const names: Record<CheckId, [string, string, string]> = {
  kill: ['Emergency stop', 'must be off', 'The emergency stop is on, so nothing goes out.'],
  size: ['Order size', `at most ${count(limits.orderSize)} shares`, 'The order is too big.'],
  position: ['Position', `at most ${count(limits.position)} shares, even if everything fills`, 'With this order it could hold too many shares.'],
  price: ['Price', `at most ${dollars(limits.collar)} from the market`, 'The price is too far from the market. It looks like a mistake.'],
  pace: ['Pace', `at most ${limits.burst} messages at once`, 'Too many messages at once. Something runs wild.'],
}

// Push an order at the risk gate and see which fixed limit stops it.
export function FenceLab() {
  const [o, setO] = useState<Order>({ buy: true, shares: 1800, away: 0.05, held: 400, burst: 3, killed: false })
  const set = (part: Partial<Order>) => setO((old) => ({ ...old, ...part }))
  const list = checks(o)
  const no = refusedBy(o)
  const stop = list.findIndex((c) => !c.ok)
  return (
    <Panel>
      <div className="grid gap-x-0 gap-y-6 lg:grid-cols-[1fr_2.5rem_1.1fr_2.5rem_0.8fr]">
        <div className="rounded-md border border-dashed border-foreground/60 p-4 sm:p-5">
          <h3 className="flex items-center gap-2 font-semibold"><Bot className="size-4" />The model wants</h3>
          <p className="mt-1 mb-5 text-sm text-muted-foreground">to buy {count(o.shares)} shares, {o.away === 0 ? 'at the market price' : `${dollars(Math.abs(o.away))} ${o.away > 0 ? 'above' : 'below'} the market`}.</p>
          <div className="grid gap-3">
            <SliderField label="Shares" name="Shares" min={100} max={3000} step={100} value={o.shares} text={count(o.shares)} onChange={(shares) => set({ shares })} />
            <SliderField label="Away from the market" name="Away from the market" min={-5} max={5} step={0.05} value={o.away} text={dollars(o.away)} onChange={(away) => set({ away: Math.round(away * 100) / 100 })} />
            <SliderField label="Already holds" name="Already holds" min={-2000} max={2000} step={100} value={o.held} text={count(o.held)} onChange={(held) => set({ held })} />
            <SliderField label="Messages at once" name="Messages at once" min={1} max={200} step={1} value={o.burst} text={count(o.burst)} onChange={(burst) => set({ burst })} />
          </div>
        </div>
        <Wire on />
        <div className="rounded-md border-2 border-foreground p-4 sm:p-5">
          <h3 className="font-semibold">The risk gate</h3>
          <p className="mt-1 mb-3 text-sm text-muted-foreground">Plain numbers in C++. The model can read them, not change them.</p>
          <ul>
            {list.map((c, i) => {
              const later = stop >= 0 && i > stop
              return (
                <li key={c.id} className={cn('flex items-center gap-3 border-t py-2 text-sm', later && 'text-muted-foreground')}>
                  <span className={cn('grid size-6 shrink-0 place-items-center rounded-sm', later ? 'bg-muted' : c.ok ? 'bg-good text-card' : 'bg-miss text-card')}>
                    {later ? <Minus className="size-3.5" /> : c.ok ? <Check className="size-3.5" /> : <X className="size-3.5" />}
                    <span className="sr-only">{later ? 'Not checked any more' : c.ok ? 'Passed' : 'Refused'}</span>
                  </span>
                  <span><span className="font-medium">{names[c.id][0]}</span><span className="block text-xs text-muted-foreground">{names[c.id][1]}</span></span>
                </li>
              )
            })}
          </ul>
          <label className="mt-2 flex min-h-11 items-center justify-between gap-3 border-t pt-3 text-sm font-medium">Press the emergency stop<Switch checked={o.killed} onCheckedChange={(killed) => set({ killed })} /></label>
        </div>
        <Wire on={!no} />
        <div className={cn('flex flex-col rounded-md border p-4 transition-colors sm:p-5', no ? 'bg-well' : 'border-good')} aria-live="polite">
          <h3 className="flex items-center gap-2 font-semibold"><Landmark className="size-4" />The exchange</h3>
          <div className="my-auto grid justify-items-center gap-3 py-8 text-center">
            {no ? <CircleSlash className="size-10 text-miss" /> : <Check className="size-10 text-good" />}
            <p className="text-lg font-semibold">{no ? 'Never sees it' : 'Gets the order'}</p>
            <p className="text-sm text-muted-foreground">{no ? names[no][2] : 'All five checks said yes.'}</p>
          </div>
        </div>
      </div>
    </Panel>
  )
}

// A wire that is cut when the gate says no.
const Wire = ({ on }: { on: boolean }) => (
  <div aria-hidden="true" className="flex items-center justify-center max-lg:h-6">
    <span className={cn('h-0.5 w-full transition-colors max-lg:h-full max-lg:w-0.5', on ? 'bg-primary' : 'bg-[repeating-linear-gradient(90deg,var(--wire)_0_4px,transparent_4px_9px)] max-lg:bg-[repeating-linear-gradient(0deg,var(--wire)_0_4px,transparent_4px_9px)]')} />
  </div>
)
