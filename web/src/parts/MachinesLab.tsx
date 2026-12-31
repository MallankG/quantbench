import { useEffect, useMemo, useState } from 'react'
import { Check, CircleDashed, HeartPulse, House, Pause, Play, Skull, VolumeX, type LucideIcon } from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { boardAt, jobCount, lengthOfRun, momentsOf, type Mood, type Run } from '@/lib/cluster'
import { cn } from '@/lib/utils'
import { SliderField } from './fields'
import { Panel } from './Page'
import recording from '../recorded/cluster.json'

const run = recording as unknown as Run
const colours = ['bg-s1', 'bg-s2', 'bg-s3', 'bg-s4']
const moods: Record<Mood, { icon: LucideIcon; name: string }> = {
  away: { icon: CircleDashed, name: 'Not here yet' }, working: { icon: HeartPulse, name: 'Working' }, silent: { icon: VolumeX, name: 'Silent' },
  lost: { icon: Skull, name: 'Counts as dead' }, home: { icon: House, name: 'Finished' },
}
const TICK = 50, SLOWER = 5 // a run of some seconds is too quick to follow
const colourOf = (worker: string) => colours[run.workers.indexOf(worker)]

// A real run on made-up days, played back more slowly than it happened.
export function MachinesLab() {
  const end = lengthOfRun(run)
  const moments = useMemo(() => momentsOf(run), [])
  const [ms, setMs] = useState(moments[0].ms)
  const [playing, setPlaying] = useState(false)
  useEffect(() => {
    if (!playing) return
    const t = setInterval(() => setMs((x) => Math.min(x + TICK / SLOWER, end)), TICK)
    return () => clearInterval(t)
  }, [playing, end])
  useEffect(() => { if (ms >= end) setPlaying(false) }, [ms, end])
  const board = useMemo(() => boardAt(run, ms), [ms])
  const now = moments.findLastIndex((m) => m.ms <= ms)
  const clock = (x: number) => `${(x / 1000).toFixed(1)} s`

  return (
    <Panel id="machine-run">
      <div className="mb-5 flex flex-wrap items-center justify-between gap-3">
        <h3 className="text-lg font-semibold">{jobCount(run)} backtests, {run.workers.length} workers, and one of them dies</h3>
        <Badge variant="outline" className="h-6">Recorded run, {run.recorded}</Badge>
      </div>
      <div className="grid items-start gap-x-10 gap-y-6 lg:grid-cols-[minmax(0,1.5fr)_minmax(0,1fr)]">
        <div className="min-w-0">
          <ul className="grid grid-cols-2 gap-2 sm:grid-cols-4" aria-label="The workers">
            {run.workers.map((name) => {
              const w = board.workers[name]
              const { icon: Icon, name: mood } = moods[w.mood]
              const bad = w.mood === 'silent' || w.mood === 'lost'
              return (
                <li key={name} className="min-w-0 rounded-md bg-well p-3 text-sm">
                  <p className="flex items-center gap-2 font-semibold"><span aria-hidden="true" className={cn('size-3 rounded-[2px]', colourOf(name))} />Worker {name}</p>
                  <p className={cn('mt-1.5 flex items-center gap-1.5', bad && 'font-medium text-miss')}><Icon aria-hidden="true" className="size-4 shrink-0" />{mood}</p>
                  <p className="narrow mt-1 text-muted-foreground"><span className="num">{w.done}</span> done{w.stock && `, has ${w.stock}`}</p>
                </li>
              )
            })}
          </ul>
          <div className="mt-5 grid gap-1.5" role="img" aria-label={`${board.done} of ${jobCount(run)} jobs have an answer. ${run.workers.map((w) => `Worker ${w}: ${board.workers[w].done}`).join(', ')}.`}>
            {run.stocks.map((stock, r) => (
              <div key={stock} className="flex items-center gap-2 sm:gap-3">
                <span className="narrow w-11 shrink-0 text-sm">{stock}</span>
                <div className="grid flex-1 grid-cols-12 gap-[3px] sm:grid-cols-24">
                  {board.jobs.slice(r * run.settings, (r + 1) * run.settings).map((j, i) => (
                    <span key={i} className={cn('narrow grid h-5 place-items-center rounded-[2px] text-[11px] leading-none font-semibold sm:h-6',
                      j.state === 'done' ? cn(colourOf(j.by[0]), 'text-white dark:text-black') : j.state === 'lent' ? 'border-2 border-foreground' : 'border border-input/50')}>
                      {j.state === 'waiting' ? '' : j.by.length > 1 ? '2' : j.by[0]}
                    </span>
                  ))}
                </div>
              </div>
            ))}
          </div>
          <p className="mt-3 text-sm text-muted-foreground">One square is one backtest. Empty: waiting. Outlined: a worker has borrowed it, 2 means that two have it. Filled: the answer of that worker is stored.</p>
        </div>

        <div className="min-w-0">
          <ol className="grid gap-1" aria-label="What happens">
            {moments.map((m, i) => (
              <li key={m.title}>
                <button type="button" aria-pressed={i === now} onClick={() => { setPlaying(false); setMs(m.ms) }}
                  className={cn('flex min-h-11 w-full items-center gap-3 rounded-sm px-3 py-2 text-left text-sm hover:bg-accent focus-visible:outline-2 focus-visible:outline-ring', i === now && 'bg-accent')}>
                  <span className="num w-12 shrink-0 text-muted-foreground">{clock(m.ms)}</span>
                  <span className="flex-1 font-medium">{m.title}</span>
                  {i <= now && <Check aria-hidden="true" className="size-4 shrink-0 text-muted-foreground" />}
                </button>
              </li>
            ))}
          </ol>
          <p className="mt-4 min-h-28 border-t pt-4 break-words" aria-live="polite">{now >= 0 ? moments[now].text : 'The coordinator reads the plan and waits for workers.'}</p>
        </div>
      </div>
      <div className="mt-6 grid items-end gap-x-6 gap-y-3 sm:grid-cols-[auto_minmax(0,1fr)]">
        <Button className="min-w-28 max-sm:h-11" onClick={() => { if (ms >= end) setMs(0); setPlaying(!playing) }}>{playing ? <Pause /> : <Play />}{playing ? 'Pause' : 'Play'}</Button>
        <SliderField label={`Time in the run, played ${SLOWER} times slower`} name="Time in the run" min={0} max={end} step={10} value={ms} text={`${clock(ms)}, ${board.done} of ${jobCount(run)} done`} onChange={(v) => { setPlaying(false); setMs(v) }} />
      </div>
    </Panel>
  )
}
