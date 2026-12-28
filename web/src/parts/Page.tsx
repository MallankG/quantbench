import type { ReactNode } from 'react'
import { cn } from '@/lib/utils'
import { linkTo, type PageId } from '@/lib/pages'
import { parts, type PartId } from './system'

export const measure = 'mx-auto max-w-[84rem] px-4 sm:px-8'
const strip: PartId[][] = [['feed'], ['reader'], ['database'], ['query', 'backtest', 'options', 'ai'], ['risk']]

// The same system as on the home page, as one thin line: where am I? The parts
// that all read from the database stand together.
function YouAreHere({ here }: { here: PartId[] }) {
  return (
    <nav aria-label="Where this page sits in the system" className="border-t max-lg:hidden">
      <ol className="narrow flex h-11 items-center text-[13px]">
        {strip.map((group, i) => (
          <li key={group[0]} className={cn('flex items-center', i > 0 && 'flex-1')}>
            {i > 0 && <span aria-hidden="true" className="mx-3 h-px min-w-3 flex-1 bg-border" />}
            <ul className="flex gap-1">
              {group.map((id) => {
                const on = here.includes(id)
                const { name, link } = parts[id]
                return (
                  <li key={id}>
                    {on || !link ? <span aria-current={on ? 'step' : undefined} className={cn('inline-block py-1 whitespace-nowrap', on ? 'rounded-sm bg-primary px-2 font-semibold text-primary-foreground' : 'text-muted-foreground')}>{name}</span>
                      : <a href={linkTo(link.page, link.section)} className={cn('inline-block py-1 whitespace-nowrap text-muted-foreground hover:text-foreground hover:underline', group.length > 1 && 'px-2')}>{name}</a>}
                  </li>
                )
              })}
            </ul>
          </li>
        ))}
      </ol>
    </nav>
  )
}

export function Page({ title, lead, here, children }: { title: string; lead: ReactNode; here?: PartId[]; children: ReactNode }) {
  return (
    <>
      <div className="cover">
        <div className={measure}>
          <div className="grid gap-x-12 gap-y-4 pt-8 pb-8 lg:grid-cols-[minmax(0,2fr)_minmax(0,3fr)] lg:pt-10 lg:pb-9">
            <h1 tabIndex={-1} className="text-[2.25rem] leading-[1.05] font-semibold sm:text-[2.75rem]">{title}</h1>
            <div className="max-w-[68ch] text-[17px] leading-relaxed text-muted-foreground lg:pt-1.5">{lead}</div>
          </div>
          {here && <YouAreHere here={here} />}
        </div>
      </div>
      <div className={cn(measure, 'pb-20')}>{children}</div>
    </>
  )
}

// A rule, the name on the left and what it is about on the right, then the thing
// itself over the whole width.
export function SectionHead({ id, title, text }: { id?: string; title: string; text?: ReactNode }) {
  return (
    <div className="grid gap-x-12 gap-y-2 border-t-2 border-foreground pt-3.5 lg:grid-cols-[minmax(0,2fr)_minmax(0,3fr)]">
      <h2 id={id} className="text-[1.375rem] leading-tight font-semibold sm:text-2xl">{title}</h2>
      {text && <div className="max-w-[72ch] text-muted-foreground">{text}</div>}
    </div>
  )
}
export function Section({ id, title, text, children, className }: { id?: string; title: string; text?: ReactNode; children?: ReactNode; className?: string }) {
  return (
    <section id={id} className={cn('mt-12 md:mt-16', className)}>
      <SectionHead title={title} text={text} />
      {children && <div className="mt-6">{children}</div>}
    </section>
  )
}

export function Panel({ id, className, children }: { id?: string; className?: string; children: ReactNode }) {
  return <div id={id} className={cn('min-w-0 rounded-md border bg-card p-4 text-card-foreground sm:p-5', className)}>{children}</div>
}
export const anchor = (page: PageId, section: string, text: string) => <a href={linkTo(page, section)} className="font-medium text-primary underline underline-offset-4">{text}</a>
