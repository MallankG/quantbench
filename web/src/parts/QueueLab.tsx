import { useEffect, useState } from 'react'
import { ArrowLeft, ArrowRight, Check, Hourglass, Pause, Play, RotateCcw } from 'lucide-react'
import { Button } from '@/components/ui/button'
import type { FillRule } from '@/api/types'
import { count } from '@/lib/format'
import { lineAfter, sharesAhead, story } from '@/lib/queue'
import { cn } from '@/lib/utils'
import { PickField } from './fields'
import { Panel } from './Page'

// A line of people who all want to buy at one price, step by step.
export function QueueLab() {
  const [at, setAt] = useState(0)
  const [rule, setRule] = useState<FillRule>('queue')
  const [playing, setPlaying] = useState(false)
  const line = lineAfter(at, rule)
  const ahead = sharesAhead(line)
  const now = at > 0 ? story[at - 1] : null
  const end = at === story.length

  useEffect(() => {
    if (!playing) return
    const t = setTimeout(() => (at < story.length ? setAt(at + 1) : setPlaying(false)), at === 0 ? 300 : 3800)
    return () => clearTimeout(t)
  }, [playing, at])
  const go = (n: number) => { setPlaying(false); setAt(n) }

  const everyone = [...line.orders, ...(line.you ? [line.you] : [])].sort((a, b) => a.arrival - b.arrival)
  return (
    <Panel id="line">
      <div className="flex flex-wrap items-end justify-between gap-x-8 gap-y-4">
        <div className="max-w-[58ch]">
          <h3 className="text-lg font-semibold">Everybody here wants to buy at <span className="num">$42.61</span></h3>
          <p className="mt-1 text-muted-foreground">Sellers trade with the first in line. The number on each order says who came first.</p>
        </div>
        <PickField label="When do you count as filled?" name="Fill rule" value={rule} onChange={setRule} choices={[{ value: 'queue', name: 'Queue rule' }, { value: 'strict', name: 'Strict rule' }]} />
      </div>

      <div className="mt-5 rounded-md bg-well px-3 py-4 sm:px-4">
        <div className="mb-2 flex justify-between text-xs text-muted-foreground"><span>First in line</span><span>Last</span></div>
        <ol className="flex h-20 items-stretch gap-1" aria-label="The line, first to last">
          {everyone.map((o) => {
            const you = o === line.you
            const done = you && line.filled
            return (
              <li key={o.name} style={{ flexGrow: o.shares, flexBasis: 0 }}
                className={cn('flex min-w-0 flex-col justify-between rounded-sm px-2 py-1.5 text-sm transition-[flex-grow] duration-500 sm:px-2.5',
                  you ? 'min-w-14 bg-signal text-signal-ink' : 'border border-input/60 bg-secondary', done && 'ring-2 ring-good ring-offset-2 ring-offset-well')}>
                <span className="flex items-center justify-between gap-1 font-semibold">{o.name}<span className="num text-xs font-normal opacity-75">#{o.arrival}</span></span>
                <span className="num truncate text-xs">{o.shares}<span className="max-sm:hidden"> shares</span></span>
              </li>
            )
          })}
          {everyone.length === 0 && <li className="grid flex-1 place-items-center text-sm text-muted-foreground">The line is empty</li>}
        </ol>
      </div>

      <div className="mt-6 grid gap-x-10 gap-y-6 md:min-h-28 md:grid-cols-[1.5fr_1fr]">
        <div aria-live="polite">
          <p className="num text-sm text-muted-foreground">Step {at} of {story.length}</p>
          <h4 className="mt-1 text-lg font-semibold">{now?.title ?? 'Three orders are waiting'}</h4>
          <p className="mt-1.5 max-w-[60ch]">{now?.text ?? 'A, B and C were here before you. Press Next to join the line.'}</p>
          {now && rule === 'strict' && at === 6 && <p className="mt-2 max-w-[60ch] text-miss">The strict rule does not count this. It only believes a trade at a worse price, so it misses fills like this one.</p>}
        </div>
        <dl className="grid grid-cols-2 content-start gap-6">
          <div><dt className="text-sm text-muted-foreground">Shares ahead of you</dt><dd className="mt-1 num text-3xl leading-none font-semibold">{line.you ? count(ahead) : '–'}</dd></div>
          <div><dt className="text-sm text-muted-foreground">Your order</dt>
            <dd className={cn('mt-2 flex items-center gap-2 text-lg font-semibold', line.filled && 'text-good')}>{line.filled ? <><Check className="size-5" />Filled</> : line.you ? <><Hourglass className="size-5" />Waiting</> : 'Not sent'}</dd></div>
        </dl>
      </div>
      <div className="mt-6 flex flex-wrap items-center gap-2">
        <Button className="min-w-28 max-sm:h-11" disabled={end} onClick={() => go(at + 1)}>Next<ArrowRight /></Button>
        <Button variant="outline" className="max-sm:h-11" disabled={at === 0} onClick={() => go(at - 1)}><ArrowLeft />Back</Button>
        <Button variant="ghost" className="max-sm:h-11" onClick={() => { if (end) setAt(0); setPlaying(!playing) }}>{playing ? <Pause /> : <Play />}{playing ? 'Pause' : 'Play'}</Button>
        <Button variant="ghost" className="max-sm:h-11" disabled={at === 0} onClick={() => go(0)}><RotateCcw />Start again</Button>
      </div>
    </Panel>
  )
}
