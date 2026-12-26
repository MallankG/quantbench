import type { QueryAnswer } from '@/api/types'
import { Bars } from '@/charts/Bars'
import { Plot } from '@/charts/Plot'
import { clockTicks } from '@/charts/scale'
import { Table, TableBody, TableCell, TableHead, TableHeader, TableRow } from '@/components/ui/table'
import { clock, count, dollars, figures, seconds, took } from '@/lib/format'
import { isMoney } from '@/lib/plan'

const isTime = (c: { name: string; type: string }) => /time/.test(c.type) || /^(bucket|time|t|ts)$/.test(c.name)
const timeText = (v: number | string) => clock(seconds(v), seconds(v) % 60 !== 0)

// Is this column in dollars? Only if the plan says so: an average of a price is
// money, a count is not.
function moneyIn(answer: QueryAnswer, column: string) {
  const m = answer.plan.select.find((s) => (typeof s === 'string' ? s === column : (s.as ?? '') === column))
  if (!m) return false
  if (typeof m === 'string') return isMoney(answer.plan.table, m)
  return m.fn === 'vwap' || (m.fn !== 'count' && !!m.col && isMoney(answer.plan.table, m.col))
}

export function AnswerView({ answer }: { answer: QueryAnswer }) {
  const { columns, rows, stats } = answer
  const show = (i: number, v: string | number | null) =>
    v === null ? '' : isTime(columns[i]) ? timeText(v) : typeof v === 'string' ? v : moneyIn(answer, columns[i].name) ? dollars(v, Math.abs(v) >= 1000 ? 0 : 4) : figures(v, 6)
  const time = columns.findIndex(isTime)
  const number = columns.findIndex((_, i) => i !== time && rows.length > 0 && rows.every((r) => typeof r[i] === 'number'))
  // The highest ten minutes of a day are a ranking, not a line through time.
  const ranking = answer.plan.order_by?.some((o) => o.col !== columns[time]?.name) ?? false
  const line = time >= 0 && number >= 0 && rows.length > 3 && !ranking
  const inOrder = line ? [...rows].sort((a, b) => seconds(a[time]!) - seconds(b[time]!)) : rows
  const word = columns.findIndex((c, i) => i !== time && rows.length > 0 && rows.every((r) => typeof r[i] === 'string') && c.name !== 'day')
  const first = time >= 0 ? time : word
  const bars = !line && first >= 0 && number >= 0 && rows.length > 1 && rows.length <= 12
  const all = stats.blocks_read + stats.blocks_skipped
  return (
    <div className="grid gap-6">
      {rows.length === 0 && <p>Nothing matches this question.</p>}
      {line && (
        <Plot title={columns[number].name.replaceAll('_', ' ')} x={inOrder.map((r) => seconds(r[time]!))} label="Time" xText={(s) => clock(s)} xTicks={clockTicks}
          yText={(v) => show(number, v)} yTick={(v) => (moneyIn(answer, columns[number].name) && Math.abs(v) < 1000 ? dollars(v, v !== 0 && Math.abs(v) < 0.1 ? 3 : 2) : figures(v, 3))}
          series={[{ name: columns[number].name, color: 'var(--s1)', area: true, values: inOrder.map((r) => r[number] as number) }]} zero={!/mid|price|bid|ask|vwap/.test(columns[number].name)} />
      )}
      {bars && (
        <Bars title={columns[number].name.replaceAll('_', ' ')} label={columns[number].name} bars={rows.map((r) => ({ key: String(r[first]), name: <span className="num">{show(first, r[first])}</span>, value: r[number] as number, text: show(number, r[number]) }))} />
      )}
      {rows.length > 0 && !(bars && columns.length === 2) && (
          <Table label="The answer as a table" boxClassName="max-h-80 rounded-md border">
            <TableHeader className="sticky top-0 z-10 bg-card"><TableRow>{columns.map((c) => <TableHead key={c.name} className="font-mono">{c.name}</TableHead>)}</TableRow></TableHeader>
            <TableBody>{rows.slice(0, 200).map((r, i) => <TableRow key={i}>{r.map((v, j) => <TableCell key={j} className="num whitespace-nowrap">{show(j, v)}</TableCell>)}</TableRow>)}</TableBody>
          </Table>
      )}
      <dl className="grid grid-cols-2 gap-x-6 gap-y-3 text-sm sm:grid-cols-4">
        <Fact name="Rows read" value={count(stats.rows_scanned)} />
        <Fact name="Rows that matched" value={count(stats.rows_matched)} />
        <Fact name="Blocks skipped" value={`${count(stats.blocks_skipped)} of ${count(all)}`} />
        <Fact name="Time in the engine" value={took(stats.micros)} />
      </dl>
      {answer.notes?.length > 0 && <ul className="list-disc space-y-1 pl-5 text-sm text-muted-foreground">{answer.notes.map((n) => <li key={n}>{n}</li>)}</ul>}
    </div>
  )
}
const Fact = ({ name, value }: { name: string; value: string }) => <div><dt className="text-xs text-muted-foreground">{name}</dt><dd className="num font-semibold">{value}</dd></div>
