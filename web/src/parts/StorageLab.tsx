import { useState } from 'react'
import { Slider } from '@/components/ui/slider'
import { ToggleGroup, ToggleGroupItem } from '@/components/ui/toggle-group'
import { clock, count, percent } from '@/lib/format'
import { bitsOf, blockTimes, CLOSE, eventTimes, OPEN, pack, touches } from '@/lib/packing'
import { cn } from '@/lib/utils'
import { Panel } from './Page'
import { SliderField } from './fields'
import { Term } from './Term'

const COLUMNS = ['seq', 'time', 'order', 'price', 'qty', 'type', 'side']
const BLOCKS = blockTimes(14)
const questions = {
  price: { name: 'Highest price', needs: ['time', 'price'] },
  shares: { name: 'Shares bought', needs: ['time', 'qty', 'side'] },
  all: { name: 'All', needs: COLUMNS },
}

// Drag the time range: whole blocks fall away, and so do the columns that the
// question does not need.
export function SkipLab() {
  const [range, setRange] = useState([10.5 * 3600, 11.75 * 3600])
  const [q, setQ] = useState<keyof typeof questions>('price')
  const needs = questions[q].needs
  const reads = BLOCKS.filter((b) => touches(b, range[0], range[1])).length
  const total = BLOCKS.length * COLUMNS.length
  return (
    <Panel id="skip">
      <h3 className="text-lg font-semibold">Read only what you need</h3>
      <p className="mt-1.5 text-muted-foreground">A day is a table. It is cut into columns, and each column into <Term word="block">blocks</Term>. Each block knows its first and last time, so most of them never have to be opened.</p>
      <div className="mt-5 grid gap-x-8 gap-y-3 sm:grid-cols-[1.3fr_1fr]">
        <div>
          <span className="mb-1.5 block text-sm font-medium">Question</span>
          <ToggleGroup aria-label="Question" value={q} onValueChange={(v) => setQ(v as typeof q)} className="flex w-full">
            {Object.entries(questions).map(([id, x]) => <ToggleGroupItem key={id} value={id} className="px-2">{x.name}</ToggleGroupItem>)}
          </ToggleGroup>
        </div>
        <div>
          <div className="flex justify-between text-sm"><span className="font-medium">Between</span><output className="num font-semibold">{clock(range[0])} and {clock(range[1])}</output></div>
          <Slider thumbs={[{ label: 'From', text: clock(range[0]) }, { label: 'Until', text: clock(range[1]) }]} min={OPEN} max={CLOSE} step={300} value={range} minStepsBetweenThumbs={1} onValueChange={setRange} />
        </div>
      </div>
      <div className="mt-5 grid grid-cols-[auto_repeat(7,minmax(0,1fr))] gap-x-1 gap-y-[3px] text-xs" role="img" aria-label={`${reads * needs.length} of ${total} blocks are read`}>
        <span />
        {COLUMNS.map((c) => <span key={c} className={cn('truncate pb-1 text-center', needs.includes(c) ? 'font-semibold' : 'text-muted-foreground')}>{c}</span>)}
        {BLOCKS.map((b) => {
          const hit = touches(b, range[0], range[1])
          return [
            <span key={b.from} className={cn('num pr-2 leading-5 whitespace-nowrap', hit ? 'font-medium' : 'text-muted-foreground')}>{clock(b.from)}</span>,
            ...COLUMNS.map((c) => (
              <span key={b.from + c} className={cn('h-5 rounded-[3px] transition-colors duration-200', hit && needs.includes(c) ? 'bg-s1' : hit || needs.includes(c) ? 'bg-accent' : 'bg-muted')} />
            )),
          ]
        })}
      </div>
      <p className="mt-5 text-[15px]" aria-live="polite">
        <strong className="text-2xl font-semibold tracking-tight">{reads * needs.length} of {total}</strong> blocks are read. {percent(1 - (reads * needs.length) / total)} of the day is never touched.
      </p>
    </Panel>
  )
}

const steps = [
  { name: 'As they are', text: 'Eight event times in nanoseconds. A computer normally spends 64 bits on each, though most of them never change.' },
  { name: 'Only the change', text: 'Keep the first one. For the others, store how much later they came. The numbers are much smaller now.' },
  { name: 'Take away the smallest', text: 'Subtract the smallest change from all of them. It is stored once, in front.' },
  { name: 'Pack them', text: 'Now the largest number says how many bits are needed. The empty ones on the left are dropped, and the rest is stored side by side.' },
]
const WIDTH = 64

export function PackLab() {
  const [step, setStep] = useState(0)
  const [uneven, setUneven] = useState(0.4)
  const values = eventTimes(uneven)
  const p = pack(values)
  const shown = step === 0 ? values : step === 1 ? [p.first, ...p.changes] : [p.first, ...p.rests]
  const packedBits = 2 * 64 + 7 * p.bits // the first value and the smallest change, then the packed rest
  return (
    <Panel id="pack">
      <h3 className="text-lg font-semibold">Make the numbers small</h3>
      <p className="mt-1.5 text-muted-foreground">Times and prices change little from row to row. So store the change, with only the bits that it needs. This is called <Term word="bit-packing">bit-packing</Term>.</p>
      <ToggleGroup aria-label="Step" value={String(step)} onValueChange={(v) => setStep(Number(v))} className="mt-5 grid w-full grid-cols-2 sm:grid-cols-4">
        {steps.map((s, i) => <ToggleGroupItem key={s.name} value={String(i)} className="px-1.5 text-xs">{s.name}</ToggleGroupItem>)}
      </ToggleGroup>
      <p className="mt-4 min-h-[4.5rem] text-[15px]" aria-live="polite">{steps[step].text}</p>
      <div className="mt-2 grid gap-2.5">
        {shown.map((v, i) => {
          const packed = step === 3 && i > 0
          const bits = bitsOf(v, WIDTH)
          const used = bits.indexOf(1) < 0 ? 0 : WIDTH - bits.indexOf(1)
          return (
            <div key={i} className="grid grid-cols-[1fr_auto] items-center gap-3 max-sm:grid-cols-1 max-sm:gap-0.5">
              <svg viewBox={`0 0 ${WIDTH * 6} 12`} className="h-auto w-full" aria-hidden="true">
                {bits.map((b, j) => {
                  const lead = WIDTH - j > (packed ? p.bits : used)
                  return <rect key={j} x={j * 6} y="0" width="5" height="12" rx="1" fill={lead ? 'var(--muted)' : b ? 'var(--s1)' : 'var(--wire)'} opacity={packed && lead ? 0 : 1} style={{ transition: 'opacity 0.3s' }} />
                })}
              </svg>
              <code className={cn('num w-36 text-right font-mono text-xs max-sm:w-auto max-sm:text-left', i > 0 && step > 0 ? 'font-medium' : 'text-muted-foreground')}>{count(v)}</code>
            </div>
          )
        })}
      </div>
      <div className="mt-5 grid items-end gap-x-8 gap-y-3 sm:grid-cols-2">
        <p className="text-[15px]" aria-live="polite">
          <strong className="text-2xl font-semibold tracking-tight">{step < 3 ? 8 * 64 : packedBits} bits</strong>{step === 3 ? `: ${p.bits} for each change, plus 128 bits of head. With 65,536 rows in a block, the head hardly counts.` : ' for eight numbers.'}
        </p>
        <SliderField label="Events arrive" name="How unevenly events arrive" min={0} max={1} step={0.05} value={uneven} text={uneven < 0.34 ? 'evenly' : uneven < 0.67 ? 'normally' : 'in bursts'} onChange={setUneven} />
      </div>
    </Panel>
  )
}
