import type { ReactNode } from 'react'
import { cn } from '@/lib/utils'
import { linkTo, type PageId } from '@/lib/pages'
import { parts, type PartId } from './system'

const strip: PartId[][] = [['feed'], ['reader'], ['database'], ['query', 'backtest', 'options', 'ai'], ['risk']]

// The same system as on the home page, as one thin line: where am I? The parts
// that all read from the database stand together in one box.
function YouAreHere({ here }: { here: PartId[] }) {
  return (
    <nav aria-label="Where this page sits in the system" className="mb-8 max-lg:hidden">
      <ol className="flex items-center text-xs">
        {strip.map((group, i) => (
          <li key={group[0]} className={cn('flex items-center', i > 0 && 'flex-1')}>
            {i > 0 && <span aria-hidden="true" className="mx-3 h-px min-w-3 flex-1 bg-wire" />}
            <ul className={cn('flex gap-1', group.length > 1 && 'rounded-lg border p-1')}>
              {group.map((id) => {
                const on = here.includes(id)
                const { name, link } = parts[id]
                return (
                  <li key={id}>
                    {on || !link ? <span aria-current={on ? 'step' : undefined} className={cn('inline-block py-1 whitespace-nowrap', on ? 'rounded-md bg-primary px-2 font-medium text-primary-foreground' : 'text-muted-foreground')}>{name}</span>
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
    <div className="mx-auto max-w-[78rem] px-4 pt-8 pb-24 sm:px-8 md:pt-10">
      {here && <YouAreHere here={here} />}
      <h1 tabIndex={-1} className="text-4xl font-semibold sm:text-5xl">{title}</h1>
      <div className="mt-4 max-w-[62ch] text-lg text-muted-foreground">{lead}</div>
      {children}
    </div>
  )
}

export function Section({ id, title, text, children, className }: { id?: string; title: string; text?: ReactNode; children?: ReactNode; className?: string }) {
  return (
    <section id={id} className={cn('mt-16 scroll-mt-20 md:mt-20', className)}>
      <h2 className="text-2xl font-semibold sm:text-3xl">{title}</h2>
      {text && <div className="mt-2.5 max-w-[66ch] text-muted-foreground">{text}</div>}
      {children && <div className="mt-6">{children}</div>}
    </section>
  )
}

export function Panel({ id, className, children }: { id?: string; className?: string; children: ReactNode }) {
  return <div id={id} className={cn('min-w-0 scroll-mt-20 rounded-lg border bg-card p-4 text-card-foreground sm:p-6', className)}>{children}</div>
}
export const anchor = (page: PageId, section: string, text: string) => <a href={linkTo(page, section)} className="font-medium text-primary underline underline-offset-4">{text}</a>
