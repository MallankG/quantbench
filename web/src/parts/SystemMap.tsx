import { useEffect, useMemo, useState } from 'react'
import { ArrowLeft, ArrowRight, Pause, Play, Route, X } from 'lucide-react'
import { Button } from '@/components/ui/button'
import { ToggleGroup, ToggleGroupItem } from '@/components/ui/toggle-group'
import { useWidth } from '@/charts/useWidth'
import { calm, cn } from '@/lib/utils'
import { linkTo } from '@/lib/pages'
import { Exhibits } from './Exhibits'
import { layoutFor, lengthOf, rounded } from './layout'
import { journey, parts, wires, type PartId } from './system'

const SPEED = 80 // pixels per second

// The whole system on one page. Small messages travel along the wires. Click a
// part to read about it, or follow one message from start to end.
export function SystemMap() {
  const [ref, width] = useWidth<HTMLDivElement>(1200)
  const [chosen, setChosen] = useState<PartId>('database')
  const [stop, setStop] = useState<number | null>(null)
  const [playing, setPlaying] = useState(false)
  const [words, setWords] = useState<'simple' | 'engineer'>('simple')
  const [moving, setMoving] = useState(() => !calm())
  const map = useMemo(() => layoutFor(width), [width])
  const now = stop === null ? null : journey[stop]
  const part = now?.part ?? chosen
  const p = parts[part]

  useEffect(() => {
    if (!playing || stop === null) return
    const t = setTimeout(() => (stop < journey.length - 1 ? setStop(stop + 1) : setPlaying(false)), 5200)
    return () => clearTimeout(t)
  }, [playing, stop])

  const go = (to: number) => { setPlaying(false); setStop(to) }
  return (
    <div id="map">
      <div className="mb-5 flex flex-wrap items-center gap-2">
        <Button onClick={() => { setStop(0); setPlaying(!calm()) }}><Route />Follow one message</Button>
        <Button variant="ghost" onClick={() => setMoving(!moving)} aria-pressed={!moving}>{moving ? <Pause /> : <Play />}{moving ? 'Pause' : 'Move'}</Button>
        <ToggleGroup className="sm:ml-auto" value={words} onValueChange={(v) => setWords(v as typeof words)} aria-label="How to explain it">
          <ToggleGroupItem value="simple">Simple words</ToggleGroupItem>
          <ToggleGroupItem value="engineer">Engineer's view</ToggleGroupItem>
        </ToggleGroup>
      </div>

      <div ref={ref} className="relative" style={{ height: map.height }}>
        <svg width={width} height={map.height} className="absolute inset-0" aria-hidden="true">
          {wires.map(([from, to]) => {
            const points = map.route(from, to)
            const d = rounded(points)
            const followed = now?.from === from && now.part === to
            const lit = !now && (chosen === from || chosen === to)
            const seconds = lengthOf(points) / SPEED
            const many = Math.max(1, Math.round(seconds / 1.1))
            const [x, y] = points.at(-1)!
            const [px, py] = points.at(-2)!
            const turn = (Math.atan2(y - py, x - px) * 180) / Math.PI
            return (
              <g key={from + to}>
                <path d={d} fill="none" stroke={followed ? 'var(--signal)' : lit ? 'var(--primary)' : 'var(--wire)'} strokeWidth={followed ? 2.5 : 1.5} />
                <path d="M-7 -4L0 0L-7 4" transform={`translate(${x} ${y}) rotate(${turn})`} fill="none" stroke={followed ? 'var(--signal)' : lit ? 'var(--primary)' : 'var(--wire)'} strokeWidth="1.5" />
                {moving && !now && Array.from({ length: many }, (_, i) => (
                  <rect key={i} x="-4" y="-2.5" width="8" height="5" rx="1" fill="var(--s1)">
                    <animateMotion dur={`${seconds.toFixed(2)}s`} begin={`${(-(i * seconds) / many).toFixed(2)}s`} repeatCount="indefinite" path={d} rotate="auto" />
                  </rect>
                ))}
                {followed && !calm() && (
                  <rect key={stop} x="-9" y="-6" width="18" height="12" rx="2" fill="var(--signal)" stroke="var(--card)" strokeWidth="2">
                    <animateMotion dur={`${Math.max(0.8, seconds).toFixed(2)}s`} repeatCount="indefinite" path={d} rotate="auto" />
                  </rect>
                )}
              </g>
            )
          })}
        </svg>
        {map.below && <Exhibits below={map.below} />}
        {(Object.keys(parts) as PartId[]).map((id) => {
          const { x, y, w, h } = map.boxes[id]
          const { name, tag, icon: Icon } = parts[id]
          const on = part === id
          return (
            <button key={id} type="button" aria-pressed={on} onClick={() => { setStop(null); setPlaying(false); setChosen(id) }}
              style={{ left: x, top: y, width: w, height: h }}
              className={cn(
                'absolute flex flex-col justify-center gap-0.5 rounded-md border bg-card px-3 text-left transition-colors hover:border-primary focus-visible:outline-2 focus-visible:outline-offset-1 focus-visible:outline-ring',
                id === 'ai' ? 'border-dashed border-input' : 'border-input',
                on && 'border-solid border-primary bg-primary text-primary-foreground',
                on && now && 'border-signal bg-signal text-signal-ink hover:border-signal',
              )}>
              <span className="flex items-center gap-2 text-[15px] leading-tight font-semibold"><Icon className="size-4 shrink-0 max-[420px]:hidden" />{name}</span>
              <span className={cn('narrow text-[13px] leading-tight', on ? 'opacity-85' : 'text-muted-foreground')}>{tag}</span>
            </button>
          )
        })}
      </div>

      <div className="mt-5 rounded-md border bg-card" aria-live="polite">
        {now && stop !== null && (
          <div className="flex items-center gap-1 border-b py-1.5 pr-1.5 pl-5">
            <span className="num text-sm font-medium text-signal-text">Stop {stop + 1} of {journey.length}</span>
            <span className="ml-auto flex gap-1">
              <Button variant="ghost" size="icon" aria-label="Stop before" disabled={stop === 0} onClick={() => go(stop - 1)}><ArrowLeft /></Button>
              <Button variant="ghost" size="icon" aria-label={playing ? 'Pause the journey' : 'Play the journey'} onClick={() => { if (stop === journey.length - 1) setStop(0); setPlaying(!playing) }}>{playing ? <Pause /> : <Play />}</Button>
              <Button variant="ghost" size="icon" aria-label="Next stop" disabled={stop === journey.length - 1} onClick={() => go(stop + 1)}><ArrowRight /></Button>
              <Button variant="ghost" size="icon" aria-label="Leave the journey" onClick={() => { setStop(null); setPlaying(false); setChosen(now.part) }}><X /></Button>
            </span>
          </div>
        )}
        <div className="grid gap-x-10 gap-y-5 p-4 sm:p-5 md:min-h-40 md:grid-cols-[1.6fr_1fr]">
          <div>
            <h3 className="text-lg font-semibold">{p.name}</h3>
            <p className="mt-1.5 max-w-[62ch] break-words">{now ? now[words] : p[words]}</p>
          </div>
          <div className="flex flex-col items-start gap-4 md:border-l md:pl-8">
            <dl className="grid grid-cols-[auto_1fr] gap-x-4 gap-y-1.5 text-sm">
              <dt className="text-muted-foreground">Goes in</dt><dd>{p.goesIn}</dd>
              <dt className="text-muted-foreground">Comes out</dt><dd>{p.comesOut}</dd>
            </dl>
            {p.link && <Button asChild variant="outline" size="sm" className="mt-auto max-sm:h-10"><a href={linkTo(p.link.page, p.link.section)}>{p.link.text}<ArrowRight /></a></Button>}
          </div>
        </div>
      </div>
    </div>
  )
}
