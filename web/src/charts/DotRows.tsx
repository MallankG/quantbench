import { useState } from 'react'
import type { Dots } from '@/lib/results'
import { figures, short } from '@/lib/format'
import { Frame } from './Frame'
import { Tip } from './Plot'
import { linear, logarithmic, powersOfTen, range, ticks } from './scale'
import { useWidth } from './useWidth'

const COLORS = ['var(--s1)', 'var(--s2)', 'var(--s3)', 'var(--s4)']
const RIGHT = 16
const BOTTOM = 40

// A row for each thing that was measured and a dot for each way of measuring it.
// Good for comparing: the eye only has to go left and right.
export function DotRows({ chart }: { chart: Dots }) {
  const [ref, width] = useWidth<HTMLDivElement>()
  const [row, setRow] = useState<number | null>(null)
  const narrow = width < 560
  const longest = Math.max(...chart.rows.map((r) => r.length))
  // On a phone a long name goes above its row, so the dots keep the whole width.
  const above = narrow && longest > 12
  const left = above ? 12 : Math.min(longest * 7 + 16, width * 0.45)
  const line = above ? 44 : 30
  const height = chart.rows.length * line + BOTTOM
  const values = chart.series.flatMap((s) => s.values.flatMap((v) => (v ? [v[0] - (v[1] ?? 0), v[0] + (v[1] ?? 0)] : [])))
  const good = values.filter((v) => v > 0)
  const domain: [number, number] = chart.x.log ? [Math.min(...good) / 1.4, Math.max(...good) * 1.4] : range(values, true)
  const at = (chart.x.log ? logarithmic : linear)(domain, [left, width - RIGHT])
  const marks = chart.x.log ? powersOfTen(domain, Math.floor((width - left) / 70)) : ticks(domain, Math.floor((width - left) / 80))
  const y = (i: number) => i * line + (above ? line - 13 : line / 2)
  const unit = chart.x.unit ? ` ${chart.x.unit}` : ''
  const text = (v: [number, number?] | null) => (v ? `${figures(v[0], 3)}${v[1] ? ` ± ${figures(v[1], 2)}` : ''}` : 'none')
  return (
    <Frame title={chart.title} note={chart.note} keys={chart.series.map((s, i) => ({ name: s.name, color: COLORS[i], mark: 'dot' }))}
      table={{ head: ['', ...chart.series.map((s) => `${s.name}${chart.x.unit ? ` (${chart.x.unit})` : ''}`)], rows: chart.rows.map((r, i) => [r, ...chart.series.map((s) => text(s.values[i]))]) }}>
      <div ref={ref} className="relative" style={{ height }}>
        <svg width={width} height={height} className="chart absolute inset-0 touch-pan-y" role="img" tabIndex={0} aria-label={`${chart.title}. Use the up and down arrow keys to read values.`}
          onPointerMove={(e) => { const i = Math.floor((e.clientY - e.currentTarget.getBoundingClientRect().top) / line); setRow(i < chart.rows.length ? i : null) }}
          onPointerLeave={() => setRow(null)} onBlur={() => setRow(null)}
          onKeyDown={(e) => {
            const by = { ArrowDown: 1, ArrowUp: -1 }[e.key]
            if (!by) return
            e.preventDefault()
            setRow((r) => Math.min(chart.rows.length - 1, Math.max(0, r === null ? 0 : r + by)))
          }}>
          {marks.map((v) => <g key={v}><line x1={at(v)} x2={at(v)} y1={0} y2={height - BOTTOM} className={v === 0 ? 'axis-line' : 'grid-line'} /><text x={at(v)} y={height - BOTTOM + 16} textAnchor="middle">{short(v)}</text></g>)}
          <text x={(left + width - RIGHT) / 2} y={height - 5} textAnchor="middle">{chart.x.label}{chart.x.unit && ` (${chart.x.unit})`}</text>
          {row !== null && <rect x={0} width={width} y={row * line} height={line} rx={6} fill="var(--accent)" opacity={0.6} />}
          {chart.rows.map((r, i) => (
            <g key={r}>
              <text x={above ? 4 : left - 14} y={above ? i * line + 14 : y(i) + 4} textAnchor={above ? 'start' : 'end'} className="row-name">{r}</text>
              {chart.series.map((s, k) => {
                const v = s.values[i]
                // Error bars of one row stand a little apart, so none hides another.
                const lift = chart.series.some((o) => o.values[i]?.[1]) ? (k - (chart.series.length - 1) / 2) * 5 : 0
                return v && (
                  <g key={s.name}>
                    {!!v[1] && <line x1={at(v[0] - v[1])} x2={at(v[0] + v[1])} y1={y(i) + lift} y2={y(i) + lift} stroke={COLORS[k]} strokeWidth="2" strokeLinecap="round" opacity="0.55" />}
                    <circle cx={at(v[0])} cy={y(i) + lift} r={5} fill={COLORS[k]} stroke="var(--card)" strokeWidth="1.5" />
                  </g>
                )
              })}
            </g>
          ))}
        </svg>
        {row !== null && (
          <Tip x={left + (width - left) / 2} width={width}>
            <p className="font-semibold">{chart.rows[row]}</p>
            {chart.series.map((s, i) => <p key={s.name} className="flex items-center gap-2"><span className="size-2 rounded-full" style={{ background: COLORS[i] }} /><span className="text-muted-foreground">{s.name}</span><span className="num ml-auto font-medium">{text(s.values[row])}{s.values[row] && unit}</span></p>)}
          </Tip>
        )}
      </div>
    </Frame>
  )
}
