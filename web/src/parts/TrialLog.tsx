import { useEffect, useMemo, useState } from 'react'
import { Ban, FileCheck, FlaskConical, Link2, Link2Off, TriangleAlert, type LucideIcon } from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Bars } from '@/charts/Bars'
import { percent, signed } from '@/lib/format'
import { firstBreak, flatter, type Trial } from '@/lib/trials'
import { cn } from '@/lib/utils'
import { Term } from './Term'
import { Panel } from './Page'
import recording from '../recorded/trials.json'

const kinds: Record<Trial['kind'], { icon: LucideIcon; name: string }> = {
  backtest: { icon: FlaskConical, name: 'Try' }, refused: { icon: Ban, name: 'Refused' }, failed: { icon: TriangleAlert, name: 'Failed' }, report: { icon: FileCheck, name: 'Report' },
}
const title = (t: Trial) => t.hypothesis ?? t.text ?? t.error?.message ?? ''

export function TrialLog() {
  const [changed, setChanged] = useState(false)
  const [n, setN] = useState(1)
  const [broken, setBroken] = useState<number | null | undefined>(undefined) // undefined: not checked yet
  // Someone polishes the first bad result. The next line then no longer fits.
  const victim = useMemo(() => recording.lines.findIndex((l) => ((JSON.parse(l) as Trial).result?.improvement.mean ?? 0) < 0), [])
  const lines = useMemo(() => recording.lines.map((l, i) => (changed && i === victim ? flatter(l) : l)), [changed, victim])
  const trials = useMemo(() => lines.map((l) => JSON.parse(l) as Trial), [lines])
  useEffect(() => {
    let current = true
    void firstBreak(lines).then((b) => { if (current) setBroken(b) }, () => undefined)
    return () => { current = false }
  }, [lines])
  const t = trials.find((x) => x.n === n) ?? trials[0]
  if (!t) return <Panel><p className="text-muted-foreground">Being measured. The log appears here after the first run.</p></Panel>
  const score = t.result?.improvement
  return (
    <Panel id="trials">
      <div className="mb-5 flex flex-wrap items-center justify-between gap-3">
        <h3 className="font-semibold">The trial log</h3>
        <Badge variant="outline" className={cn('h-6', recording.sample && 'border-miss text-miss')}>{recording.sample ? 'Placeholder, not a real run' : `Recorded run, ${recording.recorded.slice(0, 10)}`}</Badge>
      </div>
      <div className="grid items-start gap-x-10 gap-y-6 md:grid-cols-[minmax(0,1fr)_minmax(0,1.25fr)]">
        <ol className="max-h-[26rem] overflow-y-auto rounded-md border" aria-label="All tries">
          {trials.map((x) => {
            const { icon: Icon, name } = kinds[x.kind]
            const gain = x.result?.improvement.mean
            const off = typeof broken === 'number' && x.n >= broken
            return (
              <li key={x.n} className="border-b last:border-0">
                <button type="button" aria-pressed={x.n === t.n} onClick={() => setN(x.n)}
                  className={cn('flex min-h-12 w-full items-start gap-3 px-3 py-2.5 text-left text-sm outline-none hover:bg-accent focus-visible:ring-[3px] focus-visible:ring-ring/50 focus-visible:ring-inset', x.n === t.n && 'bg-accent')}>
                  <Icon aria-hidden="true" className={cn('mt-0.5 size-4 shrink-0', x.kind === 'refused' || x.kind === 'failed' ? 'text-miss' : 'text-primary')} />
                  <span className="min-w-0 flex-1"><span className="font-medium">{name} {x.n}</span><span className="line-clamp-1 text-muted-foreground">{title(x)}</span></span>
                  {gain !== undefined && <span className={cn('num font-medium', gain < 0 && 'text-miss')}>{signed(gain)}</span>}
                  {off && <Link2Off aria-label="Does not fit the line before it" className="mt-0.5 size-4 shrink-0 text-miss" />}
                </button>
              </li>
            )
          })}
        </ol>
        <div aria-live="polite" className="min-w-0">
          <h4 className="text-lg font-semibold">{kinds[t.kind].name} {t.n}{t.verdict && `: ${t.verdict.replaceAll('_', ' ')}`}</h4>
          <p className="mt-1.5">{title(t)}</p>
          {t.settings && typeof t.settings === 'object' && (
            <dl className="mt-4 flex flex-wrap gap-x-6 gap-y-2 text-sm">{Object.entries(t.settings).map(([k, v]) => <div key={k}><dt className="text-xs text-muted-foreground">{k.replaceAll('_', ' ')}</dt><dd className="num font-medium">{String(v)}</dd></div>)}</dl>
          )}
          {t.kind === 'refused' && t.hypothesis && <p className="mt-4 rounded-md bg-well px-4 py-3 text-sm"><strong className="font-semibold">Refused:</strong> {t.error?.message}</p>}
          {score && (
            <>
              <h5 className="mt-5 mb-2 text-sm font-semibold">Better or worse than the normal settings, day by day</h5>
              <Bars label="Improvement for each day" bars={t.result!.by_day.map((d) => ({ key: d.day, name: <span className="num whitespace-nowrap">{d.day}</span>, value: d.improvement, text: signed(d.improvement) }))} />
              {score.mean === 0 ? <p className="mt-4 text-sm">These are the normal settings. All other tries are compared with them.</p> : <p className="mt-4 text-sm"><strong className="font-semibold">{percent(score.chance_above_zero_after_tries, 1)}</strong> is the score, after {score.tries} {score.tries === 1 ? 'setting' : 'settings'} tried: pure luck would look worse than this that often. It is not the chance that the idea is good. Without counting the tries it would say {percent(score.chance_above_zero, 1)}. This is the deflated <Term word="sharpe">Sharpe ratio</Term>.</p>}
            </>
          )}
          <p className="num mt-5 border-t pt-3 text-xs break-all text-muted-foreground">Fingerprint of the line before: <span className="font-mono">{t.previous.slice(0, 24)}</span></p>
        </div>
      </div>
      <div className="mt-6 flex flex-wrap items-center gap-x-5 gap-y-3 rounded-md bg-well px-4 py-3 text-sm">
        <p className="flex min-w-0 flex-1 basis-72 gap-2.5" role="status">
          {broken === undefined ? 'Checking the chain in your browser.' : broken === null ? <><Link2 className="mt-0.5 size-4 shrink-0 text-good" /><span><strong className="font-semibold">The chain holds.</strong> Your browser has just checked the fingerprint of all {lines.length} lines.</span></>
            : <><Link2Off className="mt-0.5 size-4 shrink-0 text-miss" /><span><strong className="font-semibold">The chain breaks at line {broken}.</strong> Line {victim + 1} was changed after it was written, and that shows.</span></>}
        </p>
        {victim >= 0 && <Button variant="outline" size="sm" className="max-sm:h-10" onClick={() => { setChanged(!changed); setN(victim + 1) }}>{changed ? 'Put it back' : 'Try to polish a bad result'}</Button>}
      </div>
    </Panel>
  )
}
