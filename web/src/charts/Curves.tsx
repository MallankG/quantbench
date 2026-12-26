import { useState } from 'react'
import type { Curve } from '@/lib/results'
import { figures, short } from '@/lib/format'
import { Frame } from './Frame'
import { Tip } from './Plot'
import { linear, logarithmic, path, powersOfTen, range, ticks } from './scale'
import { useWidth } from './useWidth'

const COLORS = ['var(--s1)', 'var(--s2)', 'var(--s3)', 'var(--s4)']
const ROOM = { top: 14, right: 16, bottom: 44, left: 58 }
const HEIGHT = 320
const withUnit = (v: number, unit?: string) => `${figures(v, 3)}${unit ? ` ${unit}` : ''}`

// A measured curve: every line has its own points, so the tooltip shows the
// nearest point instead of a shared crosshair.
export function CurveChart({ curve }: { curve: Curve }) {
  const [ref, width] = useWidth<HTMLDivElement>()
  const [hover, setHover] = useState<[number, number] | null>(null)
  const right = width - ROOM.right
  const bottom = HEIGHT - ROOM.bottom
  const all = curve.series.flatMap((s) => s.points)
  const domain = (values: number[], log?: boolean): [number, number] => {
    if (!log) return range(values)
    const good = values.filter((v) => v > 0)
    return [Math.min(...good) / 1.5, Math.max(...good) * 1.5]
  }
  const dx = domain(all.map((p) => p[0]), curve.x.log)
  const dy = domain(all.map((p) => p[1]), curve.y.log)
  const sx = (curve.x.log ? logarithmic : linear)(dx, [ROOM.left, right])
  const sy = (curve.y.log ? logarithmic : linear)(dy, [bottom, ROOM.top])
  const tx = curve.x.log ? powersOfTen(dx, Math.floor(width / 80)) : ticks(dx, Math.floor(width / 100))
  const ty = curve.y.log ? powersOfTen(dy) : ticks(dy, 5)
  const drawn = curve.series.slice(0, COLORS.length)
  const spot = hover && drawn[hover[0]].points[hover[1]]
  const move = (px: number, py: number) => {
    let best: [number, number] | null = null
    let near = 40 ** 2
    drawn.forEach((s, i) => s.points.forEach((p, j) => {
      const d = (sx(p[0]) - px) ** 2 + (sy(p[1]) - py) ** 2
      if (d < near) { near = d; best = [i, j] }
    }))
    setHover(best)
  }
  const press = (key: string) => {
    const flat = drawn.flatMap((s, i) => s.points.map((_, j) => [i, j] as [number, number]))
    const now = hover ? flat.findIndex(([i, j]) => i === hover[0] && j === hover[1]) : -1
    if (key === 'ArrowRight') setHover(flat[Math.min(flat.length - 1, now + 1)])
    else if (key === 'ArrowLeft') setHover(flat[Math.max(0, now - 1)])
    else return false
    return true
  }
  return (
    <Frame title={curve.title} note={curve.note} keys={drawn.map((s, i) => ({ name: s.name, color: COLORS[i] }))}
      table={{ head: ['Line', `${curve.x.label}${curve.x.unit ? ` (${curve.x.unit})` : ''}`, `${curve.y.label}${curve.y.unit ? ` (${curve.y.unit})` : ''}`], rows: curve.series.flatMap((s) => s.points.map((p) => [s.name, figures(p[0], 4), `${figures(p[1], 4)}${p[2] ? ` ± ${figures(p[2], 2)}` : ''}`])) }}>
      <div ref={ref} className="relative" style={{ height: HEIGHT }}>
        <svg width={width} height={HEIGHT} className="chart absolute inset-0 touch-pan-y" role="img" tabIndex={0} aria-label={`${curve.title}. Use the arrow keys to read values.`}
          onPointerMove={(e) => { const b = e.currentTarget.getBoundingClientRect(); move(e.clientX - b.left, e.clientY - b.top) }} onPointerLeave={() => setHover(null)} onBlur={() => setHover(null)}
          onKeyDown={(e) => { if (press(e.key)) e.preventDefault() }}>
          {ty.map((v) => <g key={v}><line x1={ROOM.left} x2={right} y1={sy(v)} y2={sy(v)} className="grid-line" /><text x={ROOM.left - 8} y={sy(v) + 4} textAnchor="end">{short(v)}</text></g>)}
          <line x1={ROOM.left} x2={right} y1={bottom} y2={bottom} className="axis-line" />
          {tx.map((v) => <text key={v} x={sx(v)} y={bottom + 18} textAnchor="middle">{short(v)}</text>)}
          <text x={(ROOM.left + right) / 2} y={HEIGHT - 6} textAnchor="middle">{curve.x.label}{curve.x.unit && ` (${curve.x.unit})`}</text>
          <text x={ROOM.left + 6} y={ROOM.top + 4}>{curve.y.label}{curve.y.unit && ` (${curve.y.unit})`}</text>
          {drawn.map((s, i) => (
            <g key={s.name}>
              <path d={path(s.points.map((p) => [sx(p[0]), sy(p[1])]))} className="line" stroke={COLORS[i]} />
              {s.points.map((p, j) => (
                <g key={j}>
                  {!!p[2] && <line x1={sx(p[0])} x2={sx(p[0])} y1={sy(curve.y.log ? Math.max(p[1] - p[2], p[1] / 5) : p[1] - p[2])} y2={sy(p[1] + p[2])} stroke={COLORS[i]} strokeWidth="1.5" />}
                  <circle cx={sx(p[0])} cy={sy(p[1])} r={hover?.[0] === i && hover[1] === j ? 6 : 4.5} fill={COLORS[i]} stroke="var(--card)" strokeWidth="2" />
                </g>
              ))}
            </g>
          ))}
        </svg>
        {hover && spot && (
          <Tip x={sx(spot[0])} width={width}>
            <p><strong className="num">{withUnit(spot[1], curve.y.unit)}</strong></p>
            <p className="num text-muted-foreground">{curve.x.label} {withUnit(spot[0], curve.x.unit)}</p>
            <p className="text-muted-foreground">{drawn[hover[0]].name}</p>
          </Tip>
        )}
      </div>
    </Frame>
  )
}
