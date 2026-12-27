import { ArrowRight } from 'lucide-react'
import type { Health } from '@/api/types'
import { useLive } from '@/api/useAnswer'
import { linkTo, type PageId } from '@/lib/pages'
import { results, suites, tally } from '@/lib/results'
import { anchor, Section } from '../parts/Page'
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
  const n = tally(results)
  return (
    <div className="mx-auto max-w-[78rem] px-4 pt-10 pb-24 sm:px-8 md:pt-16">
      <h1 tabIndex={-1} className="max-w-[19ch] text-[2.6rem] leading-[1.04] font-semibold sm:text-6xl lg:max-w-none lg:text-[4rem]">
        Store the market. Replay the day.<br className="max-lg:hidden" /> Price the options.
      </h1>
      <p className="mt-6 max-w-[64ch] text-lg text-muted-foreground">
        QuantBench is a workbench for trading ideas, written in C++. It keeps every event of a trading day, lets a strategy trade that day again to see how it would have done, and works out what <Term word="option">options</Term> are worth. Where somebody published a number for the same test, it stands next to ours.
      </p>

      <section aria-labelledby="map-title" className="mt-12 md:mt-16">
        <h2 id="map-title" className="text-2xl font-semibold sm:text-3xl">How the data flows</h2>
        <p className="mt-2 mb-6 max-w-[66ch] text-muted-foreground">Everything starts with the market feed. Click a part to see what it does, or follow one message from start to end.</p>
        <SystemMap />
      </section>

      <div className="mt-6"><StatusStrip health={health} /></div>

      <Section id="start" title="Three things to try" text="No knowledge of trading needed.">
        <ol className="grid gap-px overflow-hidden rounded-lg border bg-border md:grid-cols-3">
          {tries.map((t) => (
            <li key={t.title} className="bg-card">
              <a href={linkTo(t.page, t.section)} className="group flex h-full flex-col p-6 transition-colors hover:bg-well">
                <h3 className="text-lg font-semibold">{t.title}</h3>
                <p className="mt-2 mb-6 text-muted-foreground">{t.text}</p>
                <span className="mt-auto flex items-center justify-between text-sm">
                  <span className="text-muted-foreground">{t.time}</span>
                  <span className="flex items-center gap-1.5 font-medium text-primary">Try it<ArrowRight className="size-4 transition-transform group-hover:translate-x-1 motion-reduce:transition-none" /></span>
                </span>
              </a>
            </li>
          ))}
        </ol>
      </Section>

      <Section title="Does it work? Look at the misses too" text={<>
        A project like this is easy to make look good: show the best number and leave out the rest. Here, each test names the paper or tool that it is compared with, and tests that missed stay on the page. {anchor('scores', '', 'See all scores')}
      </>}>
        <dl className="grid gap-px overflow-hidden rounded-lg border bg-border sm:grid-cols-4">
          {results.length === 0 ? (
            <div className="bg-card p-6 sm:col-span-4"><dt className="text-lg font-semibold">Being measured</dt><dd className="mt-1 text-muted-foreground">The {suites.length} groups of tests are listed on the scores page. Their numbers appear there as soon as they are measured.</dd></div>
          ) : (
            <>
              <Tally n={suites.filter((s) => results.some((r) => r.suite === s.id)).length} text="groups of tests" />
              <Tally n={n.done} text="reached or measured" />
              <Tally n={n.missed} text="missed" />
              <Tally n={n.not_run} text="not run, with the reason" />
            </>
          )}
        </dl>
      </Section>
    </div>
  )
}

const Tally = ({ n, text }: { n: number; text: string }) => (
  <div className="flex flex-col-reverse justify-end bg-card p-6">
    <dt className="mt-1 text-muted-foreground">{text}</dt>
    <dd className="text-4xl font-semibold tracking-tight">{n}</dd>
  </div>
)
