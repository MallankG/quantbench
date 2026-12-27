import { Fragment } from 'react'
import { ArrowDown, ArrowRight, Bot, Braces, User, type LucideIcon } from 'lucide-react'
import { cn } from '@/lib/utils'

export interface FlowStep { who: 'you' | 'ai' | 'code'; name: string; text: string }
const kinds: Record<FlowStep['who'], { icon: LucideIcon; name: string }> = { you: { icon: User, name: 'Person' }, ai: { icon: Bot, name: 'AI' }, code: { icon: Braces, name: 'Plain code' } }

// The steps of a feature. AI steps have a dashed edge, plain code a solid one.
export function FlowRow({ steps, label }: { steps: FlowStep[]; label: string }) {
  return (
    <ol aria-label={label} className="flex flex-col items-stretch gap-1.5 md:flex-row md:gap-0">
      {steps.map((s, i) => {
        const { icon: Icon, name } = kinds[s.who]
        return (
          <Fragment key={s.name}>
            {i > 0 && <li aria-hidden="true" className="grid w-full place-items-center text-muted-foreground md:w-9 md:shrink-0"><ArrowDown className="size-4 md:hidden" /><ArrowRight className="size-4 max-md:hidden" /></li>}
            <li className={cn('min-w-0 flex-1 rounded-lg border bg-card p-4', s.who === 'ai' && 'border-dashed border-primary bg-primary/6', s.who === 'code' && 'border-input')}>
              <p className="flex items-center gap-1.5 text-xs text-muted-foreground"><Icon className="size-3.5" />{name}</p>
              <p className="mt-1.5 leading-snug font-semibold">{s.name}</p>
              <p className="mt-1 text-sm text-muted-foreground">{s.text}</p>
            </li>
          </Fragment>
        )
      })}
    </ol>
  )
}
