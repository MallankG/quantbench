import type { ReactNode } from 'react'

export interface Bar { name: ReactNode; key: string; value: number; text: string; color?: string }

// Horizontal bars from a shared zero line, with the number at the end. Below
// zero they grow to the left.
export function Bars({ bars, label, max, title }: { bars: Bar[]; label: string; max?: number; title?: string }) {
  const top = max ?? Math.max(...bars.map((b) => Math.abs(b.value)), 1e-12)
  const minus = bars.some((b) => b.value < 0)
  const list = (
    <dl aria-label={label} className="grid grid-cols-[minmax(5rem,auto)_1fr_auto] items-center gap-x-4 gap-y-2.5 text-sm">
      {bars.map((b) => {
        const share = `${Math.min(100, (Math.abs(b.value) / top) * 100)}%`
        const bar = <span className="block h-4 min-w-px transition-[width] duration-300" style={{ width: share, background: b.color ?? 'var(--s1)', borderRadius: b.value < 0 ? '4px 0 0 4px' : '0 4px 4px 0' }} />
        return (
          <div key={b.key} className="col-span-3 grid grid-cols-subgrid items-center">
            <dt className="text-muted-foreground">{b.name}</dt>
            <dd className="col-start-3 row-start-1 num text-right font-semibold">{b.text}</dd>
            <dd aria-hidden="true" className="col-start-2 row-start-1 flex">
              {minus && <span className="flex flex-1 justify-end border-r border-input">{b.value < 0 && bar}</span>}
              <span className={minus ? 'flex-1' : 'flex-1 border-l border-input'}>{b.value >= 0 && bar}</span>
            </dd>
          </div>
        )
      })}
    </dl>
  )
  return title ? <figure><figcaption className="mb-3 text-sm font-semibold">{title}</figcaption>{list}</figure> : list
}
