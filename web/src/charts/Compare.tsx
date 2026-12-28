import type { Result } from '@/api/types'
import { valueText } from '@/lib/values'
import { Legend } from './Frame'

export const WHERE = [
  { id: 'published', name: 'Published', color: 'var(--s2)' },
  { id: 'reproduced', name: 'Reproduced', color: 'var(--s1)' },
  { id: 'own', name: 'Own data', color: 'var(--s3)' },
] as const

const upper = (s: string) => s.charAt(0).toUpperCase() + s.slice(1)

// Tests with the same measure under one scale: a dot for each number that there
// is, with its error. How far apart are they?
export function Compare({ rows, onOpen }: { rows: Result[]; onOpen: (r: Result) => void }) {
  // Numbers that should be the same would sit on top of each other. Then the
  // distance between them is what counts.
  if (rows.every((r) => r.better === 'match' && r.published && r.reproduced)) return <Distance rows={rows} onOpen={onOpen} />
  const seen = WHERE.filter((w) => rows.some((r) => r[w.id]))
  const all = rows.flatMap((r) => seen.flatMap((w) => { const v = r[w.id]; return v ? [v.value - (v.error ?? 0), v.value + (v.error ?? 0)] : [] }))
  const low = Math.min(...all)
  const high = Math.max(...all)
  // Start at zero, unless all numbers are far away from it.
  const from = low < 0 ? low : low > high * 0.6 ? low - (high - low) * 0.1 : 0
  const span = high - from || 1
  const at = (v: number) => ((v - from) / span) * 100
  return (
    <figure>
      <figcaption className="mb-4 flex flex-wrap items-baseline justify-between gap-x-6 gap-y-1.5">
        <span className="text-sm font-semibold">{upper(rows[0].metric)}</span>
        <Legend keys={seen.map((w) => ({ name: w.name, color: w.color, mark: 'dot' }))} />
      </figcaption>
      <ul>
        {rows.map((r) => (
          <li key={r.id}>
            <button type="button" onClick={() => onOpen(r)} className="grid min-h-10 w-full grid-cols-[minmax(0,2fr)_minmax(0,3fr)] items-center gap-4 rounded-md px-1 text-left text-sm hover:bg-accent/60 focus-visible:outline-2 focus-visible:outline-offset-1 focus-visible:outline-ring">
              <span className="py-1.5 leading-snug">{r.name}</span>
              <span className="relative mx-2 h-6" title={seen.flatMap((w) => (r[w.id] ? [`${w.name}: ${valueText(r[w.id]!, r.unit)}`] : [])).join(', ')}>
                <span className="absolute inset-x-0 top-1/2 h-px bg-border" />
                {from < 0 && <span className="absolute inset-y-0 w-px bg-input" style={{ left: `${at(0)}%` }} />}
                {seen.map((w) => {
                  const v = r[w.id]
                  return v && (
                    <span key={w.id}>
                      {!!v.error && <span className="absolute top-1/2 h-1 -translate-y-1/2 rounded-[1px] opacity-40" style={{ left: `${at(v.value - v.error)}%`, width: `${((2 * v.error) / span) * 100}%`, background: w.color }} />}
                      <span className="absolute top-1/2 size-3 -translate-1/2 rounded-full border-2 border-card" style={{ left: `${at(v.value)}%`, background: w.color }} />
                    </span>
                  )
                })}
              </span>
            </button>
          </li>
        ))}
      </ul>
      <p aria-hidden="true" className="num mt-1 grid grid-cols-[minmax(0,2fr)_minmax(0,3fr)] gap-4 px-1 text-xs text-muted-foreground"><span /><span className="mx-2 flex justify-between"><span>{valueText({ value: from, error: null }, rows[0].unit, 3)}</span><span>{valueText({ value: high, error: null }, rows[0].unit, 3)}</span></span></p>
    </figure>
  )
}

function Distance({ rows, onOpen }: { rows: Result[]; onOpen: (r: Result) => void }) {
  const list = rows.map((r) => ({ r, gap: r.reproduced!.value - r.published!.value, error: r.reproduced!.error ?? 0 }))
  const far = Math.max(...list.map((x) => Math.abs(x.gap) + x.error)) || 1
  const at = (v: number) => 50 + (v / far) * 48
  const unit = rows[0].unit
  return (
    <figure>
      <figcaption className="mb-4 text-sm font-semibold">{upper(rows[0].metric)}: reproduced minus published<span className="ml-2 font-normal text-muted-foreground">the middle line is a perfect match</span></figcaption>
      <ul>
        {list.map(({ r, gap, error }) => (
          <li key={r.id}>
            <button type="button" onClick={() => onOpen(r)} className="grid min-h-9 w-full grid-cols-[minmax(0,1fr)_5.5rem] items-center gap-x-4 rounded-md max-sm:py-2 sm:grid-cols-[minmax(0,2fr)_minmax(0,3fr)_5.5rem] px-1 text-left text-sm hover:bg-accent/60 focus-visible:outline-2 focus-visible:outline-offset-1 focus-visible:outline-ring">
              <span className="leading-snug max-sm:col-span-2 sm:py-1.5">{r.name}</span>
              <span aria-hidden="true" className="relative mx-2 h-9">
                <span className="absolute inset-x-0 top-1/2 h-px bg-border" />
                <span className="absolute inset-y-0 left-1/2 w-px bg-input" />
                {error > 0 && <span className="absolute top-1/2 h-1 -translate-y-1/2 rounded-[1px] bg-s1 opacity-40" style={{ left: `${at(gap - error)}%`, width: `${at(gap + error) - at(gap - error)}%` }} />}
                <span className="absolute top-1/2 size-3 -translate-1/2 rounded-full border-2 border-card bg-s1" style={{ left: `${at(gap)}%` }} />
              </span>
              <span className="num text-right">{gap > 0 && '+'}{valueText({ value: gap }, unit, 2)}</span>
            </button>
          </li>
        ))}
      </ul>
    </figure>
  )
}
