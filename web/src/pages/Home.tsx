import { ArrowRight } from 'lucide-react'
import type { Health } from '@/api/types'
import { useLive } from '@/api/useAnswer'
import { Table, TableBody, TableCell, TableHead, TableHeader, TableRow } from '@/components/ui/table'
import { linkTo, type PageId } from '@/lib/pages'
import { results, suites, tally } from '@/lib/results'
import { cn } from '@/lib/utils'
import { Marks, MarksKey } from '../parts/Marks'
import { anchor, measure, Section, SectionHead } from '../parts/Page'
import { StatusStrip } from '../parts/Status'
import { SystemMap } from '../parts/SystemMap'
import { Term } from '../parts/Term'

const tries: { page: PageId; section: string; title: string; text: string; time: string }[] = [
  { page: 'database', section: 'query', title: 'Find the worst minute to trade', text: 'Ask the database when the gap between buyers and sellers was widest. The question is ready: press Run.', time: '1 minute' },
  { page: 'backtest', section: 'line', title: 'Stand in line', text: 'Place one order, watch others leave or trade, and see the moment when it is your turn.', time: '2 minutes' },
  { page: 'options', section: '', title: 'Watch five methods agree', text: 'Drag the stock price. A formula, a tree, a grid and two simulations work out the same option again.', time: '1 minute' },
]

export default function Home() {
  const [health] = useLive<Health>({ path: '/health' }, () => import('../recorded/health.json'))
  return (
    <>
      <div className="cover">
        <div className={cn(measure, 'pt-9 pb-8 md:pt-12')}>
          <div className="grid items-end gap-x-14 gap-y-5 lg:grid-cols-[minmax(0,1fr)_minmax(0,1.1fr)]">
            <h1 tabIndex={-1} className="text-[2.4rem] leading-[1.03] font-bold sm:text-[3.25rem]">
              Store the market. <br />Replay the day. <br />Price the options.
            </h1>
            <p className="max-w-[62ch] text-[17px] leading-relaxed text-muted-foreground lg:pb-1">
              QuantBench is a workbench for trading ideas, written in C++. It keeps every event of a trading day, lets a strategy trade that day again to see how it would have done, and works out what <Term word="option">options</Term> are worth. Where somebody published a number for the same test, it stands next to ours.
            </p>
          </div>
          {results.length > 0 && (
            <div className="mt-9 border-t pt-4">
              <div className="mb-3 flex flex-wrap items-baseline justify-between gap-x-8 gap-y-1.5">
                <p className="text-sm text-muted-foreground">One mark for each of {results.length} tests, misses included.</p>
                <MarksKey all={results} />
              </div>
              <Marks all={results} />
            </div>
          )}
        </div>
      </div>

      <div className={cn(measure, 'pb-20')}>
        <section aria-labelledby="map-title" className="mt-10">
          <div className="mb-6"><SectionHead id="map-title" title="How the data flows" text="Everything starts with the market feed. Pick a part to see what it does, or follow one message from start to end." /></div>
          <SystemMap />
        </section>

        <div className="mt-4"><StatusStrip health={health} /></div>

        <Section id="start" title="Three things to try" text="No knowledge of trading needed.">
          <ol className="divide-y border-y">
            {tries.map((t) => (
              <li key={t.title}>
                <a href={linkTo(t.page, t.section)} className="group grid items-baseline gap-x-12 gap-y-1 px-1 py-4 hover:bg-accent lg:grid-cols-[minmax(0,2fr)_minmax(0,3fr)]">
                  <h3 className="text-lg font-semibold">{t.title}</h3>
                  <span className="flex flex-wrap items-baseline gap-x-8 gap-y-2">
                    <span className="min-w-0 flex-1 basis-80 text-muted-foreground">{t.text}</span>
                    <span className="w-20 text-sm text-muted-foreground">{t.time}</span>
                    <span className="flex items-center gap-1.5 text-sm font-semibold">Try it<ArrowRight className="size-4 transition-transform group-hover:translate-x-1 motion-reduce:transition-none" /></span>
                  </span>
                </a>
              </li>
            ))}
          </ol>
        </Section>

        <Section title="Does it work? Look at the misses too" text={<>
          A project like this is easy to make look good: show the best number and leave out the rest. Here, each test names the paper or tool that it is compared with, and tests that missed stay on the page. {anchor('scores', '', 'See all scores')}
        </>}>
          {results.length === 0 ? (
            <p className="rounded-md border bg-card p-5"><strong className="font-semibold">Being measured.</strong> <span className="text-muted-foreground">The {suites.length} groups of tests are listed on the scores page. Their numbers appear there as soon as they are measured.</span></p>
          ) : <Groups />}
        </Section>
      </div>
    </>
  )
}

// The groups of tests, each with its question and how it went.
function Groups() {
  const n = tally(results)
  const number = 'num w-24 text-right max-sm:w-auto max-sm:px-1.5'
  return (
    <Table label="Groups of tests" className="font-stretch-normal" boxClassName="rounded-md border bg-card">
      <TableHeader>
        <TableRow>
          <TableHead>Group</TableHead><TableHead className="max-md:hidden">Question</TableHead>
          <TableHead className={number}><span className="max-sm:hidden">Reached or measured</span><span className="sm:hidden">Done</span></TableHead><TableHead className={number}>Missed</TableHead><TableHead className={number}>Not run</TableHead>
        </TableRow>
      </TableHeader>
      <TableBody>
        {suites.flatMap((s) => {
          const list = results.filter((r) => r.suite === s.id)
          if (list.length === 0) return []
          const t = tally(list)
          return [(
            <TableRow key={s.id}>
              <TableCell className="font-medium"><a href={linkTo('scores', s.id)} className="inline-flex min-h-6 items-center underline decoration-input underline-offset-4 hover:decoration-foreground">{s.name}</a></TableCell>
              <TableCell className="text-muted-foreground max-md:hidden">{s.question}</TableCell>
              <TableCell className={number}>{t.done}</TableCell>
              <TableCell className={cn(number, t.missed ? 'font-semibold text-miss' : 'text-muted-foreground')}>{t.missed}</TableCell>
              <TableCell className={cn(number, t.not_run ? 'font-semibold' : 'text-muted-foreground')}>{t.not_run}</TableCell>
            </TableRow>
          )]
        })}
      </TableBody>
      <tfoot>
        <tr className="border-t border-foreground/60 font-semibold">
          <th scope="row" className="px-3 py-2 text-left">{suites.filter((s) => results.some((r) => r.suite === s.id)).length} groups</th><td className="max-md:hidden" />
          <td className={cn(number, 'px-3 py-2')}>{n.done}</td><td className={cn(number, 'px-3 py-2 text-miss')}>{n.missed}</td><td className={cn(number, 'px-3 py-2')}>{n.not_run}</td>
        </tr>
      </tfoot>
    </Table>
  )
}
