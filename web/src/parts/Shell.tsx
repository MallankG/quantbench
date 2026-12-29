import { useState } from 'react'
import { Code, Compass, Menu, Moon, Sun } from 'lucide-react'
import { Button } from '@/components/ui/button'
import { Sheet } from '@/components/ui/sheet'
import { linkTo, pages, type PageId } from '@/lib/pages'
import { useTheme } from '@/lib/theme'
import { cn } from '@/lib/utils'
import { Logo } from './Logo'
import { measure } from './Page'

// Empty while the repository is private, because a visitor would only see an error.
// Once it is public: 'https://github.com/MallankG/quantbench'.
export const REPO: string = ''
export const SISTER = 'https://latencyengine.vercel.app'
export const SISTER_REPO = 'https://github.com/MallankG/LatencyEngine'

export function Header({ page, onGuide }: { page: PageId; onGuide: () => void }) {
  const [dark, flip] = useTheme()
  const [menu, setMenu] = useState(false)
  return (
    <header className="sticky top-0 z-40">
      <div className="cover border-b">
        <div className={cn(measure, 'flex h-13 items-center gap-7 max-sm:gap-2')}>
          <a href={linkTo('home')} className="flex min-h-10 broad items-center gap-2.5 text-[17px] font-bold tracking-tight"><Logo className="size-6" />QuantBench</a>
          <nav aria-label="Pages" className="flex h-full gap-1 max-lg:hidden">
            {pages.slice(1).map((p) => (
              <a key={p.id} href={linkTo(p.id)} aria-current={p.id === page ? 'page' : undefined}
                className={cn('relative flex items-center px-2.5 text-sm text-muted-foreground transition-colors hover:text-foreground', p.id === page && 'font-semibold text-foreground after:absolute after:inset-x-2.5 after:-bottom-px after:h-[3px] after:bg-primary')}>
                {p.name}
              </a>
            ))}
          </nav>
          <div className="ml-auto flex items-center gap-1">
            <Button id="guide-button" variant="outline" size="sm" className="max-sm:h-10" onClick={onGuide}><Compass />Guide</Button>
            {REPO && <Button asChild variant="ghost" size="icon" className="max-sm:hidden"><a href={REPO} aria-label="The code on GitHub"><Code /></a></Button>}
            <Button variant="ghost" size="icon" className="max-sm:size-10" aria-label={dark ? 'Use light colours' : 'Use dark colours'} onClick={flip}>{dark ? <Sun /> : <Moon />}</Button>
            <Button variant="ghost" size="icon" className="max-sm:size-10 lg:hidden" aria-label="Menu" aria-expanded={menu} onClick={() => setMenu(true)}><Menu /></Button>
          </div>
        </div>
      </div>
      <Sheet open={menu} onClose={() => setMenu(false)} title="Pages" className="w-[min(20rem,85vw)]">
        <nav aria-label="All pages" className="flex flex-col p-3">
          {pages.map((p) => (
            <a key={p.id} href={linkTo(p.id)} onClick={() => setMenu(false)} aria-current={p.id === page ? 'page' : undefined}
              className={cn('rounded-md px-3 py-3 text-lg hover:bg-accent', p.id === page && 'bg-accent font-semibold')}>{p.name}</a>
          ))}
          {REPO && <a href={REPO} className="mt-3 border-t px-3 py-4 text-muted-foreground">The code on GitHub</a>}
        </nav>
      </Sheet>
    </header>
  )
}

export function Footer() {
  const link = 'underline decoration-dotted underline-offset-4 hover:text-foreground'
  return (
    <footer className="border-t">
      <div className={cn(measure, 'grid gap-x-10 gap-y-4 py-8 text-sm text-muted-foreground md:grid-cols-[1fr_auto]')}>
        <p className="max-w-[60ch]">A personal project by Mallank Gogri. The market on this site is made up, nothing here is investment advice, and no order ever leaves the page.</p>
        <p className="flex flex-wrap gap-x-6 gap-y-2">
          {REPO && <a className={link} href={REPO}>Code</a>}
          <a className={link} href={SISTER}>LatencyEngine</a>
          <a className={link} href={linkTo('about', 'glossary')}>All terms explained</a>
        </p>
      </div>
    </footer>
  )
}
