import type { ReactNode } from 'react'
import { Table, TableBody, TableCell, TableHead, TableHeader, TableRow } from '@/components/ui/table'
import { cn } from '@/lib/utils'

export interface Key { name: string; color: string; mark?: 'line' | 'dot' | 'box' | 'dash' }

export function Legend({ keys }: { keys: Key[] }) {
  return (
    <ul className="flex flex-wrap gap-x-5 gap-y-1 narrow text-[13px] text-muted-foreground">
      {keys.map((k) => (
        <li key={k.name} className="flex items-center gap-2">
          <svg width="16" height="10" aria-hidden="true">
            {k.mark === 'dot' ? <circle cx="8" cy="5" r="4" fill={k.color} />
              : k.mark === 'box' ? <rect x="3" width="10" height="10" rx="1" fill={k.color} />
              : <line x1="1" x2="15" y1="5" y2="5" stroke={k.color} strokeWidth="2" strokeLinecap="round" strokeDasharray={k.mark === 'dash' ? '4 3' : undefined} />}
          </svg>
          {k.name}
        </li>
      ))}
    </ul>
  )
}

export interface TableData { head: string[]; rows: ReactNode[][] }

// Every chart has the same numbers as a table, for reading them exactly and
// for people who cannot see the chart.
export function Frame({ title, note, keys, table, children, className }: { title: string; note?: ReactNode; keys?: Key[]; table: TableData; children: ReactNode; className?: string }) {
  return (
    <figure className={cn('min-w-0', className)}>
      <figcaption className="mb-3 flex flex-wrap items-baseline justify-between gap-x-6 gap-y-1.5">
        <span className="text-sm font-semibold">{title}{note && <span className="ml-2 font-normal text-muted-foreground">{note}</span>}</span>
        {keys && keys.length > 1 && <Legend keys={keys} />}
      </figcaption>
      {children}
      <details className="mt-1 text-xs">
        <summary className="inline-flex min-h-8 items-center text-muted-foreground underline decoration-dotted underline-offset-4 hover:text-foreground">The numbers as a table</summary>
          <Table label={`${title}, as a table`} className="text-xs" boxClassName="mt-2 max-h-72 rounded-md border">
            <TableHeader><TableRow>{table.head.map((h) => <TableHead key={h}>{h}</TableHead>)}</TableRow></TableHeader>
            <TableBody>
              {table.rows.map((r, i) => <TableRow key={i}>{r.map((c, j) => <TableCell key={j} className="num py-1.5 whitespace-nowrap">{c}</TableCell>)}</TableRow>)}
            </TableBody>
          </Table>
      </details>
    </figure>
  )
}
