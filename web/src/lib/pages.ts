import { useEffect, useState } from 'react'

export const pages = [
  { id: 'home', name: 'Home', title: 'QuantBench: a workbench for market data, strategies and options' },
  { id: 'database', name: 'Database', title: 'Tick database' },
  { id: 'backtest', name: 'Backtester', title: 'Backtester' },
  { id: 'options', name: 'Options', title: 'Options pricer' },
  { id: 'ai', name: 'AI features', title: 'AI features' },
  { id: 'scores', name: 'Scores', title: 'Scores' },
  { id: 'about', name: 'About', title: 'How it works' },
] as const
export type PageId = (typeof pages)[number]['id']
export interface Place { page: PageId; section: string }

// The address after the # is "/page" or "/page/section".
export function readHash(hash: string): Place {
  const [, page = '', section = ''] = hash.replace(/^#/, '').split('/')
  return { page: pages.find((p) => p.id === page)?.id ?? 'home', section }
}
export const linkTo = (page: PageId, section = '') => (page === 'home' && !section ? '#/' : `#/${page}${section && `/${section}`}`)
export const goTo = (page: PageId, section = '') => { location.hash = linkTo(page, section) }

export function usePlace() {
  const [place, setPlace] = useState(() => readHash(location.hash))
  useEffect(() => {
    const read = () => setPlace(readHash(location.hash))
    addEventListener('hashchange', read)
    return () => removeEventListener('hashchange', read)
  }, [])
  return place
}
