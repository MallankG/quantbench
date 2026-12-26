import { useEffect, useRef, useState } from 'react'

// The width of an element in pixels, so that a chart is drawn at its real size
// and its text never gets stretched. The drawing must lie on top of its box
// (absolute), because a drawing inside it would keep the box from getting narrower.
export function useWidth<T extends HTMLElement>(first = 640) {
  const ref = useRef<T>(null)
  const [width, setWidth] = useState(first)
  useEffect(() => {
    const el = ref.current
    if (!el) return
    const watch = new ResizeObserver(([e]) => { if (e.contentRect.width > 0) setWidth(Math.round(e.contentRect.width)) })
    watch.observe(el)
    return () => watch.disconnect()
  }, [])
  return [ref, width] as const
}
