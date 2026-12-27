import type { ReactNode } from 'react'
import { ArrowRight } from 'lucide-react'
import { linkTo } from '@/lib/pages'
import { results, summary } from '@/lib/results'
import { useMarket } from '@/lib/useMarket'
import { AskTape } from '../parts/AskTape'
import { FenceLab } from '../parts/FenceLab'
import { FlowRow } from '../parts/FlowRow'
import { MoveModel } from '../parts/MoveModel'
import { Page, Section } from '../parts/Page'
import { Term } from '../parts/Term'
import { TrialLog } from '../parts/TrialLog'

function Score({ suite, children }: { suite: string; children: ReactNode }) {
  return (
    <p className="mt-6 flex flex-wrap items-baseline gap-x-6 gap-y-1 border-l-2 border-primary pl-4 text-[15px]">
      <span className="max-w-[75ch]">{children} <strong className="font-semibold">{summary(results.filter((r) => r.suite === suite))}</strong></span>
      <a href={linkTo('scores', suite)} className="inline-flex min-h-8 items-center gap-1 font-medium text-primary underline underline-offset-4">The scores<ArrowRight className="size-4" /></a>
    </p>
  )
}

export default function AiPage() {
  const market = useMarket()
  return (
    <Page here={['ai', 'risk']} title="AI features" lead="Trading firms use AI to predict, to do research and to answer questions. People and fixed limits still make the final call. QuantBench copies that: three helpers, and a fence around them.">
      <Section id="ask" title="Ask the tape" text={<>You ask in plain English. A <Term word="llm">language model</Term> fills in a query plan, the same one that you can build with menus on the database page. The C++ engine checks the plan and runs it.</>}>
        <FlowRow label="How a question becomes an answer" steps={[
          { who: 'you', name: 'You ask', text: '"Which minute had the widest spread?"' },
          { who: 'ai', name: 'The model writes a plan', text: 'It can only fill in a form. It never writes code.' },
          { who: 'code', name: 'The engine checks it', text: 'A column that does not exist is refused, not guessed.' },
          { who: 'code', name: 'The engine runs it', text: 'You get the answer, the plan and the rows used.' },
        ]} />
        <div className="mt-6"><AskTape /></div>
        <Score suite="ask-the-tape">How often does the model find the right plan?</Score>
      </Section>
      <Section id="model" title="Price-move model" text={<>A small neural network looks at the <Term word="order-book">order book</Term> and guesses whether the price will tick up or down next. A market maker can lean a little in that direction.</>}>
        <MoveModel market={market} />
        <Score suite="fi-2010">Does it reach the scores that its authors published?</Score>
        <Score suite="own-days">Does it work on days that it never saw?</Score>
      </Section>
      <Section id="research" title="Research assistant" text="An agent suggests one change to a strategy, runs the backtest and writes a short note. Try enough ideas and one of them looks good by luck. So every try is written down, also the bad ones, and the score gets lower with each one.">
        <FlowRow label="How the research assistant works" steps={[
          { who: 'ai', name: 'Has an idea', text: 'It must say what it expects, and why, before it sees a result.' },
          { who: 'code', name: 'The lab checks it', text: 'Only settings on an approved list. The two final days stay closed.' },
          { who: 'code', name: 'The backtest runs', text: 'Same engine, same costs, same queue rule.' },
          { who: 'code', name: 'One line in the log', text: 'The log can only grow. A line that is changed later shows.' },
          { who: 'you', name: 'You decide', text: 'The report is a suggestion, nothing more.' },
        ]} />
        <div className="mt-6"><TrialLog /></div>
        <Score suite="research-assistant">Does it back a good idea and reject a bad one?</Score>
      </Section>
      <Section id="fence" title="The fence around the AI" text={<>Whatever a model suggests, the order has to pass the <Term word="risk-gate">risk gate</Term>. It is not smart, and that is the point: five fixed checks that nothing can talk its way past. Move the sliders and try.</>}>
        <FenceLab />
      </Section>
    </Page>
  )
}
