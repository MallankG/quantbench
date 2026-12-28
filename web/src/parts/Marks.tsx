import type { Result } from '@/api/types'
import { suites, tally } from '@/lib/results'
import { cn } from '@/lib/utils'

// Every test as one mark, group by group. The misses are part of the picture:
// that is the point of it.
export function Marks({ all, className }: { all: Result[]; className?: string }) {
  const n = tally(all)
  if (all.length === 0) return null
  return (
    <div role="img" aria-label={`${all.length} tests: ${n.done} reached or measured, ${n.missed} missed, ${n.not_run} not run.`} className={cn('marks', className)}>
      {suites.flatMap((s) => {
        const list = all.filter((r) => r.suite === s.id)
        return list.map((r, i) => <span key={r.id} title={r.status === 'done' ? undefined : `${s.name}: ${r.name}`} className={cn(r.status, i === list.length - 1 && 'end')} />)
      })}
    </div>
  )
}

const Key = ({ className }: { className: string }) => <span aria-hidden="true" className="marks inline-flex"><span className={className} /></span>

export function MarksKey({ all }: { all: Result[] }) {
  const n = tally(all)
  return (
    <ul className="flex flex-wrap gap-x-5 gap-y-1 text-sm">
      <li className="flex items-center gap-2"><Key className="done" /><span><b className="num font-semibold">{n.done}</b> reached or measured</span></li>
      <li className="flex items-center gap-2"><Key className="missed" /><span><b className="num font-semibold">{n.missed}</b> missed</span></li>
      <li className="flex items-center gap-2"><Key className="not_run" /><span><b className="num font-semibold">{n.not_run}</b> not run</span></li>
    </ul>
  )
}
