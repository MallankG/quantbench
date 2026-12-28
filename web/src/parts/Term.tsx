import { useRef, useState, type PointerEvent, type ReactNode } from 'react'
import { Popover, PopoverContent, PopoverTrigger } from '@/components/ui/popover'
import { glossary, type Word } from '../glossary'

// A word with a dotted line under it. Point at it or tap it for its meaning.
export function Term({ word, children }: { word: Word; children?: ReactNode }) {
  const [open, setOpen] = useState(false)
  const closing = useRef<ReturnType<typeof setTimeout>>(undefined)
  const [name, meaning] = glossary[word]
  const mouse = (show: boolean) => (e: PointerEvent) => {
    if (e.pointerType !== 'mouse') return
    clearTimeout(closing.current)
    if (show) setOpen(true)
    else closing.current = setTimeout(() => setOpen(false), 120)
  }
  return (
    <Popover open={open} onOpenChange={setOpen}>
      <PopoverTrigger className="relative cursor-help rounded-sm after:absolute after:-inset-1.5 underline decoration-primary decoration-dotted decoration-2 underline-offset-4 hover:decoration-solid focus-visible:outline-2 focus-visible:outline-offset-1 focus-visible:outline-ring"
        onPointerEnter={mouse(true)} onPointerLeave={mouse(false)}
        // The mouse has already opened it: a click must not close it again.
        onClick={(e) => { if (open && (e.nativeEvent as globalThis.PointerEvent).pointerType === 'mouse') e.preventDefault() }}>
        {children ?? name.toLowerCase()}
      </PopoverTrigger>
      <PopoverContent side="top" onOpenAutoFocus={(e) => e.preventDefault()} onCloseAutoFocus={(e) => e.preventDefault()} onPointerEnter={mouse(true)} onPointerLeave={mouse(false)} aria-label={name} className="text-left text-sm font-normal tracking-normal">
        <p className="font-semibold">{name}</p>
        <p className="mt-1 text-muted-foreground">{meaning}</p>
      </PopoverContent>
    </Popover>
  )
}
