import { useRef, useState } from 'react'
import { Play } from 'lucide-react'
import { Button } from '@/components/ui/button'
import type { Question, QueryAnswer } from '@/api/types'
import { useAnswer, useLive } from '@/api/useAnswer'
import { inWords } from '@/lib/plan'
import { cn } from '@/lib/utils'
import { AnswerView } from './Answer'
import { Panel } from './Page'
import { PlanView } from './PlanView'
import { Held, Source } from './Status'

export function AskTape() {
  const [list] = useLive<Question[]>({ path: '/ask' }, () => import('../recorded/ask.json'))
  const [answer, ask] = useAnswer<QueryAnswer>(() => import('../recorded/ask-answer.json'))
  const [id, setId] = useState('')
  const place = useRef<HTMLDivElement>(null)
  const questions = list.data ?? []
  const q = questions.find((x) => x.id === id) ?? questions[0]
  // A recording answers one question only. Say so when another one is chosen.
  const recorded = answer.from && answer.from !== 'live' ? questions.find((x) => JSON.stringify(x.plan) === JSON.stringify(answer.request?.body)) : undefined
  const run = (x: Question) => {
    setId(x.id)
    void ask({ path: '/query', body: x.plan })
    // The answer can be below the edge of the screen. Go there, or a press seems to do nothing.
    requestAnimationFrame(() => {
      const top = place.current?.getBoundingClientRect().top ?? 0
      if (innerWidth < 1024) place.current?.scrollIntoView({ block: 'start' })
      else if (top < 0 || top > innerHeight - 200) place.current?.scrollIntoView({ block: 'center' })
    })
  }
  return (
    <Panel>
      <div className="grid items-start gap-x-10 gap-y-8 lg:grid-cols-[minmax(0,1fr)_minmax(0,1.3fr)]">
        <div className="min-w-0">
          <h3 className="mb-3 font-semibold">Prepared questions</h3>
          <ul className="grid gap-1">
            {questions.map((x) => (
              <li key={x.id}>
                <button type="button" aria-pressed={q?.id === x.id} onClick={() => run(x)}
                  className={cn('flex min-h-11 w-full items-center gap-3 rounded-md px-3 py-2 text-left hover:bg-accent focus-visible:outline-2 focus-visible:outline-offset-1 focus-visible:outline-ring', q?.id === x.id && 'bg-accent font-medium')}>
                  <span className="flex-1">{x.question}</span><Play className="size-4 shrink-0 text-primary" />
                </button>
              </li>
            ))}
            {questions.length === 0 && <li className="h-56 rounded-md bg-well" />}
          </ul>
          <p className="mt-6 rounded-md border border-input px-4 py-3 text-[15px]"><strong className="font-semibold">No language model runs on this public site.</strong> These questions were prepared beforehand, and their plans run live in the engine. The score below comes from recorded runs with 100 questions.</p>
        </div>
        {q && (
          <div className="min-w-0">
            <div className="mb-3 flex min-h-6 items-center justify-between gap-3"><h3 className="font-semibold">How it was understood</h3><Source answer={answer} /></div>
            <p className="mb-3">{inWords(q.plan)}</p>
            {q.note && <p className="mb-3 text-sm text-muted-foreground">{q.note}</p>}
            <PlanView plan={q.plan} />
            <div ref={place} className="mt-6 mb-3"><h3 className="font-semibold">Answer</h3><p className="mt-1 text-sm text-muted-foreground lg:hidden">{q.question}</p></div>
            {recorded && recorded.id !== q.id && <p className="mb-3 font-medium text-miss">Careful with this recording. It answers another question: "{recorded.question}"</p>}
            {answer.data || answer.busy || answer.refused ? <Held answer={answer} empty="h-40"><AnswerView answer={answer.data!} /></Held> : <Button onClick={() => run(q)}><Play />Run this question</Button>}
          </div>
        )}
      </div>
    </Panel>
  )
}
