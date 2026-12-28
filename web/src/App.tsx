import { Component, lazy, Suspense, useCallback, useEffect, useRef, useState, type ReactNode } from 'react'
import { Button } from '@/components/ui/button'
import { pages, usePlace, type PageId } from '@/lib/pages'
import { recall, remember } from '@/lib/store'
import { Guide } from './parts/Guide'
import { Footer, Header } from './parts/Shell'

const views: Record<PageId, ReturnType<typeof lazy>> = {
  home: lazy(() => import('./pages/Home')),
  database: lazy(() => import('./pages/DatabasePage')),
  backtest: lazy(() => import('./pages/BacktestPage')),
  options: lazy(() => import('./pages/OptionsPage')),
  ai: lazy(() => import('./pages/AiPage')),
  scores: lazy(() => import('./pages/ScoresPage')),
  about: lazy(() => import('./pages/AboutPage')),
}

export function App() {
  const { page, section } = usePlace()
  const [guiding, setGuiding] = useState(() => page === 'home' && !section && recall('guide') !== 'seen') // a link to another page must lead there
  const main = useRef<HTMLElement>(null)
  const before = useRef(page)
  const guide = useRef(guiding)
  guide.current = guiding
  const View = views[page]

  useEffect(() => {
    document.title = page === 'home' ? pages[0].title : `${pages.find((p) => p.id === page)!.title} · QuantBench`
  }, [page])

  const endGuide = useCallback(() => { remember('guide', 'seen'); setGuiding(false) }, [])

  return (
    <>
      <a href="#main" onClick={(e) => { e.preventDefault(); main.current?.focus() }} className="sr-only z-50 rounded-md bg-primary text-primary-foreground focus:not-sr-only focus:fixed focus:px-4 focus:py-2 focus:top-2 focus:left-2">Skip to the content</a>
      <Header page={page} onGuide={() => setGuiding(true)} />
      <main ref={main} id="main" tabIndex={-1} className="min-h-[80vh] outline-none">
        <Net key={page}>
          <Suspense fallback={<p className="p-10 text-center text-muted-foreground" role="status">Loading</p>}>
            <View />
            <Arrive page={page} section={section} before={before} quiet={guide} />
          </Suspense>
        </Net>
      </main>
      <Footer />
      {guiding && <Guide onEnd={endGuide} />}
    </>
  )
}

// Drawn together with a page, so it runs once that page is really there: go to
// the section in the address, or to the top, and tell screen readers.
function Arrive({ page, section, before, quiet }: { page: PageId; section: string; before: { current: PageId }; quiet: { current: boolean } }) {
  useEffect(() => {
    const moved = before.current !== page
    before.current = page
    if (quiet.current) return // the guide does its own scrolling
    // No return value here: in new browsers scrollIntoView gives back a promise, and
    // React would call it as the clean-up when the next page opens.
    if (section) { document.getElementById(section)?.scrollIntoView(); return }
    if (!moved) return
    scrollTo(0, 0)
    document.querySelector<HTMLElement>('main h1')?.focus({ preventScroll: true })
  }, [page, section, before, quiet])
  return null
}

// A part that breaks must not take the whole page with it. After an update of
// the site, old files are gone: a reload fetches the new ones.
class Net extends Component<{ children: ReactNode }, { broken: boolean }> {
  state = { broken: false }
  static getDerivedStateFromError() { return { broken: true } }
  render() {
    if (!this.state.broken) return this.props.children
    return (
      <div role="alert" className="mx-auto grid max-w-md justify-items-start gap-4 px-4 py-24">
        <p>This page could not be shown. The site may just have been updated.</p>
        <Button onClick={() => location.reload()}>Load it again</Button>
      </div>
    )
  }
}
