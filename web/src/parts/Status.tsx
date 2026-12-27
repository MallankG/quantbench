import { useEffect, useState, type ReactNode } from 'react'
import { CircleDot, FlaskConical, History, LoaderCircle, PlugZap, RotateCw, TriangleAlert } from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { LONGEST_WAIT_MS, wake } from '@/api/client'
import type { Health } from '@/api/types'
import { useServer, type Answer } from '@/api/useAnswer'
import { cn } from '@/lib/utils'

// Is the C++ server awake? And: the market here is made up.
export function StatusStrip({ health }: { health: Answer<Health> }) {
  const { phase, since } = useServer()
  const [, tick] = useState(0)
  useEffect(() => {
    if (phase !== 'waking' && phase !== 'checking') return
    const t = setInterval(() => tick((n) => n + 1), 500)
    return () => clearInterval(t)
  }, [phase])
  const waited = Date.now() - since
  const live = health.from === 'live' ? health.data : null
  return (
    <div id="status" className="grid rounded-lg border bg-card text-sm md:grid-cols-2 md:divide-x">
      <div className="flex min-h-16 items-center gap-3 px-5 py-3" role="status">
        {phase === 'live' ? (
          <>
            <CircleDot className="size-5 shrink-0 text-good" />
            <p><strong className="font-semibold">The C++ server is awake.</strong> <span className="text-muted-foreground">What you try is worked out live{live?.commit && <>, by version <code className="font-mono text-[0.92em]">{live.commit.slice(0, 7)}</code></>}.</span></p>
          </>
        ) : phase === 'down' ? (
          <>
            <History className="size-5 shrink-0 text-miss" />
            <p className="min-w-0 flex-1"><strong className="font-semibold">The server does not answer.</strong> <span className="text-muted-foreground">You see recorded examples until it does, each with a label.</span></p>
            <Button variant="outline" size="sm" className="max-sm:h-10" onClick={() => void wake()}><RotateCw />Try again</Button>
          </>
        ) : (
          <>
            <LoaderCircle className="size-5 shrink-0 animate-spin text-primary motion-reduce:animate-none" />
            <div className="min-w-0 flex-1">
              <p><strong className="font-semibold">{phase === 'waking' ? 'Waking the server up.' : 'Looking for the server.'}</strong> <span className="text-muted-foreground">It sleeps when nobody visits.</span></p>
              <div className="mt-2 h-1 overflow-hidden rounded-full bg-muted" aria-hidden="true">
                <div className="h-full rounded-full bg-primary transition-[width] duration-500" style={{ width: `${Math.min(96, 6 + (waited / LONGEST_WAIT_MS) * 90)}%` }} />
              </div>
            </div>
          </>
        )}
      </div>
      <div className="flex min-h-16 items-center gap-3 px-5 py-3 max-md:border-t">
        <FlaskConical className="size-5 shrink-0 text-signal-text" />
        <p><strong className="font-semibold">The market here is made up.</strong> <span className="text-muted-foreground">Real Nasdaq files may not be republished, so this site trades an invented day.</span></p>
      </div>
    </div>
  )
}

// Says where the numbers in a panel come from. A recording never looks live.
export function Source({ answer, children }: { answer: Answer<unknown>; children?: ReactNode }) {
  const { phase } = useServer()
  if (answer.busy && !answer.data) return <Badge variant="secondary" className="h-6"><LoaderCircle className="animate-spin" />{phase === 'waking' ? 'Waking the server' : 'Asking the server'}</Badge>
  if (answer.from === 'live') return <Badge variant="outline" className="h-6 gap-1.5"><PlugZap className="text-good" />Live answer{children}</Badge>
  if (answer.from) return <Badge variant="outline" className="h-6 gap-1.5 border-miss text-miss"><History />{answer.from === 'sample' ? 'Placeholder, not measured' : 'Recorded example'}</Badge>
  return null
}

// Under a recorded answer: what it answers, since it ignores the settings above.
export function RecordedNote({ answer }: { answer: Answer<unknown> }) {
  const { phase } = useServer()
  if (!answer.from || answer.from === 'live') return null
  // It can be awake and still have no place for this question.
  const why = phase === 'live' ? 'The server had no answer to this right now.' : 'The server does not answer right now.'
  return (
    <p className="mb-5 flex gap-2.5 rounded-md border border-miss/40 bg-well px-4 py-3 text-sm">
      <History className="mt-0.5 size-4 shrink-0 text-miss" />
      <span>
        {answer.from === 'sample'
          ? `${why} These numbers only show what an answer looks like. They were not worked out by the engine.`
          : `${why} This is an answer it gave earlier. It does not follow the settings that you change here.`}
      </span>
    </p>
  )
}

export function Refusal({ answer }: { answer: Answer<unknown> }) {
  if (!answer.refused) return null
  return (
    <div role="alert" className="mb-5 flex gap-2.5 rounded-md border border-miss/40 bg-well px-4 py-3 text-sm">
      <TriangleAlert className="mt-0.5 size-4 shrink-0 text-miss" />
      <p>The engine refused this: {answer.refused.message}{answer.refused.choices.length > 0 && <> It knows: <span className="font-mono text-[0.92em]">{answer.refused.choices.join(', ')}</span>.</>}</p>
    </div>
  )
}

// Holds the last answer in place, a bit paler, while the next one is on its way.
// `quiet`: a panel next to it already says that this is a recording.
export function Held({ answer, children, className, quiet, empty = 'h-64' }: { answer: Answer<unknown>; children: ReactNode; className?: string; quiet?: boolean; empty?: string }) {
  return (
    <div aria-busy={answer.busy} className={cn('transition-opacity', answer.busy && answer.data !== null && 'opacity-55', className)}>
      <Refusal answer={answer} />
      {!quiet && <RecordedNote answer={answer} />}
      {answer.data !== null ? children : !answer.refused && <div className={cn('grid place-items-center rounded-md bg-well text-sm text-muted-foreground', empty)}>Waiting for the server</div>}
    </div>
  )
}
