import { useMemo, useState, type ReactNode } from 'react'
import { ArrowUpRight, ChevronRight, CircleCheck, CircleDashed, CircleX, type LucideIcon } from 'lucide-react'
import { Button } from '@/components/ui/button'
import { Sheet } from '@/components/ui/sheet'
import type { Result } from '@/api/types'
import { Compare, WHERE } from '@/charts/Compare'
import { CurveChart } from '@/charts/Curves'
import { DotRows } from '@/charts/DotRows'
import { curves, reached, results, suites, summary, tally, type Status } from '@/lib/results'
import { figures } from '@/lib/format'
import { valueText } from '@/lib/values'
import { cn } from '@/lib/utils'
import { PickField, SelectField } from '../parts/fields'
import { Page, Panel } from '../parts/Page'
import { Term } from '../parts/Term'
import { glossary } from '../glossary'

const states: Record<Status, { icon: LucideIcon; name: string; tone: string }> = {
  done: { icon: CircleCheck, name: 'Reached', tone: 'text-good' },
  missed: { icon: CircleX, name: 'Missed', tone: 'text-miss' },
  not_run: { icon: CircleDashed, name: 'Not run', tone: 'text-muted-foreground' },
}
function State({ r }: { r: Result }) {
  const { icon: Icon, name, tone } = states[r.status]
  return <span className={cn('inline-flex items-center gap-1.5 text-sm font-medium whitespace-nowrap', tone)}><Icon className="size-4" />{r.status === 'done' && !reached(r) ? 'Measured' : name}</span>
}
const Value = ({ r, where }: { r: Result; where: (typeof WHERE)[number]['id'] }) =>
  r[where] ? <span className="num font-medium">{valueText(r[where], r.unit)}</span> : <span className="text-muted-foreground"><span aria-hidden="true">–</span><span className="sr-only">none</span></span>

function Rows({ list, onOpen, groups }: { list: Result[]; onOpen: (r: Result) => void; groups?: boolean }) {
  const grid = 'md:grid-cols-[minmax(0,1fr)_8.5rem_8.5rem_8.5rem_6.5rem_1rem]'
  return (
    <div role="table" aria-label="Results">
      <div role="row" className={cn('hidden gap-4 border-b px-3 pb-2 text-xs font-medium text-muted-foreground md:grid', grid)}>
        <span role="columnheader">Test</span>{WHERE.map((w) => <span role="columnheader" key={w.id} className="text-right">{w.name}</span>)}<span role="columnheader">Result</span><span role="columnheader"><span className="sr-only">More</span></span>
      </div>
      {list.map((r) => (
        <div role="row" key={r.id} className={cn('relative grid grid-cols-3 gap-x-4 gap-y-2.5 border-b px-3 py-3 last:border-0 hover:bg-accent/50 md:items-center', grid)}>
          <span role="cell" className="max-md:col-span-2">
            {groups && <span className="block text-xs font-medium text-primary">{suites.find((s) => s.id === r.suite)?.name}</span>}
            <button type="button" onClick={() => onOpen(r)} className="text-left font-medium outline-none after:absolute after:inset-0 after:rounded-md focus-visible:after:ring-[3px] focus-visible:after:ring-ring/50">{r.name}</button>
            <span className="block text-xs text-muted-foreground">{r.metric}</span>
          </span>
          {WHERE.map((w) => (
            <span role="cell" key={w.id} className="min-w-0 break-words max-md:order-2 max-md:text-sm md:text-right"><span aria-hidden="true" className="block text-xs text-muted-foreground md:hidden">{w.name}</span><Value r={r} where={w.id} /></span>
          ))}
          <span role="cell" className="max-md:order-1 max-md:justify-self-end"><State r={r} /></span>
          <span role="cell" className="max-md:hidden"><ChevronRight aria-hidden="true" className="size-4 text-muted-foreground" /></span>
        </div>
      ))}
    </div>
  )
}

const Line = ({ name, children }: { name: string; children: ReactNode }) => (
  <div className="grid gap-x-4 border-t py-2.5 sm:grid-cols-[8.5rem_1fr]"><dt className="text-sm text-muted-foreground">{name}</dt><dd className="min-w-0 text-sm break-words">{children}</dd></div>
)
const wanted: Record<Result['better'], string> = { lower: 'Smaller is better', higher: 'Larger is better', match: 'Should be the same as the published number', none: 'Neither: it only describes' }

function Detail({ r }: { r: Result }) {
  const gap = r.published && r.reproduced ? r.reproduced.value - r.published.value : null
  return (
    <div className="p-5 sm:p-6">
      <State r={r} />
      <h2 className="mt-2 text-2xl font-semibold">{r.name}</h2>
      <p className="mt-1 text-muted-foreground">{r.metric}. {wanted[r.better]}.</p>
      <dl className="mt-6 grid gap-px overflow-hidden rounded-lg border bg-border">
        {WHERE.map((w) => (
          <div key={w.id} className="flex items-baseline justify-between gap-4 bg-card px-4 py-3">
            <dt className="flex items-center gap-2 text-sm"><span className="size-2.5 rounded-full" style={{ background: w.color }} />{w.name}</dt>
            <dd className="text-right text-lg"><Value r={r} where={w.id} /></dd>
          </div>
        ))}
      </dl>
      {gap !== null && <p className="mt-3 text-sm text-muted-foreground">Reproduced minus published: <span className="num font-medium text-foreground">{valueText({ value: gap }, r.unit)}</span>{r.published!.value !== 0 && ` (${figures((gap / r.published!.value) * 100, 2)}%)`}</p>}
      {r.why && <div className="mt-6 rounded-md bg-well px-4 py-3.5"><h3 className="font-semibold">{r.status === 'missed' ? 'Why it missed' : r.status === 'not_run' ? 'Why it did not run' : 'Good to know'}</h3><p className="mt-1">{r.why}</p></div>}
      <dl className="mt-6">
        {r.published && <Line name="Published by"><a href={r.published.url} className="text-primary underline underline-offset-4">{r.published.source}<ArrowUpRight className="ml-0.5 inline size-3.5" /></a></Line>}
        {r.reproduced?.note && <Line name="Reproduced with">{r.reproduced.note}</Line>}
        {r.own?.note && <Line name="Own data">{r.own.note}</Line>}
        {r.run && <>
          <Line name="Data">{r.run.data}</Line>
          <Line name="Settings">{r.run.settings}</Line>
          <Line name="Machine">{r.run.machine}</Line>
          <Line name="Code version"><code className="font-mono text-xs">{r.run.code}</code></Line>
          <Line name="Date"><span className="num">{r.run.date}</span></Line>
        </>}
      </dl>
    </div>
  )
}

// Rows that measure the same thing, and have a published number, can share one scale.
function sameMeasure(list: Result[]) {
  const groups = new Map<string, Result[]>()
  for (const r of list) if (r.published && (r.reproduced || r.own)) groups.set(`${r.metric}|${r.unit}`, [...(groups.get(`${r.metric}|${r.unit}`) ?? []), r])
  return [...groups.values()].filter((g) => g.length > 1 && g.length <= 24)
}

// The tests that say the most come first. A long list opens on demand.
function Tests({ list, top, onOpen }: { list: Result[]; top: string[]; onOpen: (r: Result) => void }) {
  const [every, setEvery] = useState(false)
  const first = top.flatMap((id) => list.filter((r) => r.id === id))
  const ordered = [...first, ...list.filter((r) => !first.includes(r))]
  const few = Math.max(first.length, 5)
  const long = list.length > few + 3
  return (
    <div>
      <Rows list={long && !every ? ordered.slice(0, few) : ordered} onOpen={onOpen} />
      {long && <Button variant="outline" className="mt-4" aria-expanded={every} onClick={() => setEvery(!every)}>{every ? 'Show only the main tests' : `Show all ${list.length} tests`}</Button>}
    </div>
  )
}

export function Scores({ all, charts }: { all: Result[]; charts: typeof curves }) {
  const [suite, setSuite] = useState('')
  const [status, setStatus] = useState<'all' | Status>('all')
  const [open, setOpen] = useState<Result | null>(null)
  const n = tally(all)
  const measured = suites.filter((s) => all.some((r) => r.suite === s.id))
  const waiting = suites.filter((s) => !measured.includes(s))
  const main = suites.flatMap((s) => all.filter((r) => r.id === s.top?.[0]))
  const shown = useMemo(() => measured.filter((s) => !suite || s.id === suite)
    .map((s) => ({ ...s, all: all.filter((r) => r.suite === s.id) }))
    .map((s) => ({ ...s, list: s.all.filter((r) => status === 'all' || r.status === status) }))
    .filter((s) => s.list.length > 0), [all, suite, status, measured])

  return (
    <>
      <div id="summary" className="mt-10 scroll-mt-20">
        <Panel>
          <div className="grid gap-x-10 gap-y-6 md:grid-cols-[1fr_1.4fr]">
            <dl className="grid grid-cols-3 gap-4 md:border-r md:pr-8">
              {(['done', 'missed', 'not_run'] as const).map((s) => {
                const { icon: Icon, name, tone } = states[s]
                return <div key={s} className="flex flex-col-reverse justify-end"><dt className={cn('mt-1 flex items-start gap-1.5 text-sm font-medium', tone)}><Icon className="mt-0.5 size-4 shrink-0" />{s === 'done' ? 'Reached or measured' : name}</dt><dd className="text-4xl font-semibold tracking-tight">{all.length > 0 ? n[s] : <><span aria-hidden="true">–</span><span className="sr-only">not known yet</span></>}</dd></div>
              })}
            </dl>
            <dl className="grid gap-2 text-sm">
              <div><dt className="inline font-semibold">Published: </dt><dd className="inline text-muted-foreground">somebody else measured it. The source is linked.</dd></div>
              <div><dt className="inline font-semibold">Reproduced: </dt><dd className="inline text-muted-foreground">the same test on the same data, run by QuantBench.</dd></div>
              <div><dt className="inline font-semibold">Own data: </dt><dd className="inline text-muted-foreground">the same method on data that the source never used. It cannot confirm or beat the published number.</dd></div>
            </dl>
          </div>
        </Panel>
      </div>

      {main.length > 1 && (
        <section id="main-numbers" className="mt-12 scroll-mt-20">
          <h2 className="text-2xl font-semibold">The main number of each group</h2>
          <p className="mt-1.5 max-w-[70ch] text-muted-foreground">All {all.length} tests follow below, group by group.</p>
          <Panel className="mt-5"><Rows list={main} onOpen={setOpen} groups /></Panel>
        </section>
      )}

      {all.length > 0 && (
        <div className="mt-12 flex flex-wrap items-end gap-4">
          <SelectField className="w-64 max-sm:w-full" label="Group of tests" value={suite} choices={[{ value: '', name: 'All groups' }, ...measured.map((s) => ({ value: s.id, name: s.name }))]} onChange={setSuite} />
          <PickField label="Show" name="Show" value={status} onChange={setStatus} choices={[{ value: 'all', name: 'All' }, { value: 'done', name: 'Done' }, { value: 'missed', name: 'Missed' }, { value: 'not_run', name: 'Not run' }]} />
        </div>
      )}

      {shown.map((s) => (
        <section key={s.id} id={s.id} className="mt-12 scroll-mt-20">
          <h2 className="text-2xl font-semibold">{s.name}</h2>
          <p className="mt-1.5 max-w-[70ch] text-muted-foreground">{s.question}{s.unit && <> The unit is the <Term word={s.unit}>{glossary[s.unit][0]}</Term>.</>}</p>
          <p className="mt-1.5 max-w-[70ch] font-medium">{summary(s.all)}</p>
          <Panel className="mt-5 grid gap-10">
            {charts.filter((c) => c.suite === s.id).map((c) => ('kind' in c ? <DotRows key={c.id} chart={c} /> : <CurveChart key={c.id} curve={c} />))}
            {sameMeasure(s.list).map((g) => <Compare key={g[0].metric + g[0].unit} rows={g} onOpen={setOpen} />)}
            <Tests list={s.list} top={s.top ?? []} onOpen={setOpen} />
          </Panel>
        </section>
      ))}
      {all.length > 0 && shown.length === 0 && <p className="mt-10 rounded-lg border bg-card p-8 text-center text-muted-foreground">No test has this result.</p>}

      {waiting.length > 0 && !suite && status === 'all' && (
        <section className="mt-12">
          <h2 className="text-2xl font-semibold">Being measured</h2>
          <p className="mt-1.5 max-w-[70ch] text-muted-foreground">These tests have no number yet. They appear above as soon as they do, whatever the result is.</p>
          <ul className="mt-5 grid overflow-hidden rounded-lg border bg-card sm:grid-cols-2 lg:grid-cols-3">
            {waiting.map((s) => <li key={s.id} id={s.id} className="scroll-mt-20 p-5 shadow-[0_0_0_0.5px_var(--border)]"><h3 className="font-semibold">{s.name}</h3><p className="mt-1 text-sm text-muted-foreground">{s.question}</p></li>)}
          </ul>
        </section>
      )}
      <Sheet open={!!open} onClose={() => setOpen(null)} title="How it was measured">{open && <Detail r={open} />}</Sheet>
    </>
  )
}

export default function ScoresPage() {
  return (
    <Page title="Scores" lead={<>Every number that QuantBench claims, next to the number that somebody else published, if there is one. Click a test to see the machine, the data, the settings and the source. A test that missed its target stays here, with the reason.</>}>
      <Scores all={results} charts={curves} />
    </Page>
  )
}
