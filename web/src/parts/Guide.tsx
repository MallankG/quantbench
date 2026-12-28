import { useEffect, useRef, useState } from 'react'
import { ArrowLeft, ArrowRight } from 'lucide-react'
import { Button } from '@/components/ui/button'
import { goTo, type PageId } from '@/lib/pages'

export interface GuideStep { page: PageId; at: string; title: string; text: string }
export const guideSteps: GuideStep[] = [
  { page: 'home', at: '', title: 'New here? Take a two minute tour', text: 'QuantBench is a workbench for trading ideas. You need no knowledge of trading. Eight short stops show you what each part does. You can leave at any time.' },
  { page: 'home', at: 'map', title: 'The whole system', text: 'Market events flow in from the market feed. The database keeps them, and everything else reads from it. Pick any box to read what it does.' },
  { page: 'home', at: 'status', title: 'Live or recorded?', text: 'Behind this page runs a C++ program. It sleeps when nobody visits and needs a moment to wake up. A label on every result says whether it is live.' },
  { page: 'database', at: 'builder', title: 'Ask the database', text: 'Choose from the menus and run your question. You see the answer, and also how much data was read and how much could be skipped.' },
  { page: 'backtest', at: 'line', title: 'Your place in the line', text: 'At the same price, whoever came first trades first. Step through a small example and see when your order would really have traded.' },
  { page: 'options', at: 'methods', title: 'One option, five methods', text: 'Move a slider and five methods work out the same price again. You see where they agree, how wrong they are and how long they take.' },
  { page: 'ai', at: 'fence', title: 'AI behind a fence', text: 'AI may suggest, but it never sends an order. Try to push a bad order through and see which fixed limit stops it.' },
  { page: 'scores', at: 'summary', title: 'Does it really work?', text: 'Our numbers stand next to published ones, wherever there are any. Tests that missed, or did not run, are listed too. Open a row to see how it was measured.' },
  { page: 'home', at: 'start', title: 'Now it is your turn', text: 'Three small things to try first. Words with a dotted line explain themselves. The Guide button brings this tour back.' },
]
const GAP = 14

// Next to the spot, on whichever side there is room. On a phone the card is a
// sheet at the bottom.
export function place(spot: { left: number; right: number; top: number; bottom: number } | null, w: number, h: number, vw: number, vh: number) {
  const middle = { left: (vw - w) / 2, top: (vh - h) / 2 }
  if (vw < 640) return { left: middle.left, top: vh - h - 12 }
  if (!spot) return middle
  const top = Math.min(Math.max(spot.top, 68), vh - h - 12)
  const left = Math.min(Math.max(spot.left, 12), vw - w - 12)
  if (spot.right + GAP + w <= vw - 12) return { left: spot.right + GAP, top }
  if (spot.left - GAP - w >= 12) return { left: spot.left - GAP - w, top }
  if (spot.bottom + GAP + h <= vh - 12) return { left, top: spot.bottom + GAP }
  if (spot.top - GAP - h >= 12) return { left, top: spot.top - GAP - h }
  return { left: vw - w - 24, top: vh - h - 24 }
}

export function Guide({ onEnd }: { onEnd: () => void }) {
  const [no, setNo] = useState(0)
  const dialog = useRef<HTMLDialogElement>(null)
  const hole = useRef<HTMLDivElement>(null)
  const card = useRef<HTMLDivElement>(null)
  const next = useRef<HTMLButtonElement>(null)
  const step = guideSteps[no]
  const last = no === guideSteps.length - 1

  useEffect(() => {
    if (!dialog.current!.open) dialog.current!.showModal()
  }, [])

  // Go to the page of this step, wait until the spot is there, and keep the
  // light on it while the page around it still moves.
  useEffect(() => {
    goTo(step.page)
    let target: HTMLElement | null = null
    let frame = 0
    let shown = false
    const began = performance.now()
    const follow = () => {
      frame = requestAnimationFrame(follow)
      if (step.at) {
        if (!target?.isConnected) target = document.getElementById(step.at)
        const r = target?.getBoundingClientRect()
        const away = !r || r.top > innerHeight - 120 || r.bottom < 120
        // Once at first, and again if what loads above it pushes it off the screen.
        if (target && r && (!shown || (away && performance.now() - began < 5000))) {
          shown = true
          target.scrollIntoView({ block: innerWidth < 640 || r.height > innerHeight * 0.6 ? 'start' : 'center' })
        }
      }
      if (!step.at && scrollY > 0) scrollTo(0, 0)
      const vw = document.documentElement.clientWidth
      const r = target?.getBoundingClientRect()
      const spot = r && r.width ? { left: Math.max(r.left - 6, 4), right: Math.min(r.right + 6, vw - 4), top: Math.max(r.top - 6, 4), bottom: Math.min(r.bottom + 6, innerHeight - 4) } : null
      const h = hole.current!.style
      h.left = `${spot?.left ?? vw / 2}px`
      h.top = `${spot?.top ?? innerHeight / 2}px`
      h.width = `${spot ? spot.right - spot.left : 0}px`
      h.height = `${spot ? spot.bottom - spot.top : 0}px`
      h.outlineColor = spot ? '' : 'transparent'
      const c = card.current!
      const p = place(spot, c.offsetWidth, c.offsetHeight, vw, innerHeight)
      c.style.left = `${p.left}px`
      c.style.top = `${p.top}px`
    }
    follow()
    next.current!.focus({ preventScroll: true })
    return () => cancelAnimationFrame(frame)
  }, [step])

  return (
    <dialog ref={dialog} onClose={onEnd} aria-label="Guide" className="guide" onKeyDown={(e) => {
      if (e.key === 'ArrowRight' && !last) setNo(no + 1)
      if (e.key === 'ArrowLeft' && no > 0) setNo(no - 1)
    }}>
      <div ref={hole} className="guide-hole" />
      <div ref={card} className="guide-card rounded-md border border-input bg-card p-5 shadow-[0_18px_48px_-12px_rgb(0_0_0/0.5)]">
        <div aria-live="polite">
          <h2 className="text-lg font-semibold">{step.title}</h2>
          <p className="mt-1.5 text-[15px] text-muted-foreground">{step.text}</p>
        </div>
        <div className="mt-5 flex items-center gap-2">
          {!last && <Button variant="ghost" className="-ml-3 max-sm:h-11" onClick={onEnd}>Skip</Button>}
          <span className="num text-sm text-muted-foreground">{no > 0 && <><span className="sr-only">Stop </span>{no} of {guideSteps.length - 1}</>}</span>
          <div className="ml-auto flex gap-2">
            {no > 0 && <Button variant="outline" size="icon" className="max-sm:size-11" aria-label="Back" onClick={() => setNo(no - 1)}><ArrowLeft /></Button>}
            <Button ref={next} className="max-sm:h-11" onClick={() => (last ? onEnd() : setNo(no + 1))}>{no === 0 ? 'Show me around' : last ? 'Start' : 'Next'}{!last && <ArrowRight />}</Button>
          </div>
        </div>
      </div>
    </dialog>
  )
}
