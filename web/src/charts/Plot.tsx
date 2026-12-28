import { useMemo, useState, type KeyboardEvent, type PointerEvent, type ReactNode } from 'react'
import { calm } from '@/lib/utils'
import { figures, short } from '@/lib/format'
import { Frame, type Key, type TableData } from './Frame'
import { linear, logarithmic, nearest, path, powersOfTen, range, ticks, type Scale } from './scale'
import { useWidth } from './useWidth'

export interface Series {
  name: string
  color: string
  values: (number | null)[]
  errors?: (number | null)[] // half of a 95% interval
  area?: boolean
  steps?: boolean // the value holds until the next one, as a position does
  dash?: boolean
  dots?: boolean
}
export interface Ruler { value: number; name: string }
interface Props {
  title: string
  note?: ReactNode
  x: number[]
  series: Series[]
  label: string // what the horizontal axis shows
  height?: number
  logX?: boolean
  logY?: boolean
  zero?: boolean
  xText?: (x: number) => string
  yText?: (y: number) => string
  yTick?: (y: number) => string
  xTicks?: (domain: [number, number], wanted: number) => number[]
  rulers?: Ruler[]
  marks?: { x: number; name: string }[]
  at?: number | null // a chosen x, drawn as a standing line
  onPick?: (x: number) => void
  tableEvery?: number
}

const ROOM = { top: 12, right: 14, bottom: 26, left: 54 }

// Lines over a shared horizontal axis, with a crosshair that reads out every
// line at once. The arrow keys move it too.
export function Plot(p: Props) {
  const { x, series, height = 240, xText = (v) => figures(v), yText = (v) => figures(v), yTick = (v) => short(v) } = p
  const [ref, width] = useWidth<HTMLDivElement>()
  const [hover, setHover] = useState<number | null>(null)
  const right = width - ROOM.right
  const bottom = height - ROOM.bottom

  const { sx, sy, xs, ys } = useMemo(() => {
    const all = series.flatMap((s) => s.values.flatMap((v, i) => (v === null ? [] : [v - (s.errors?.[i] ?? 0), v + (s.errors?.[i] ?? 0)])))
    const dx: [number, number] = x.length > 1 ? [x[0], x[x.length - 1]] : [x[0] - 1, x[0] + 1]
    let sy: Scale
    let ys: number[]
    if (p.logY) {
      const positive = all.filter((v) => v > 0)
      const dy: [number, number] = [Math.min(...positive) / 1.6, Math.max(...positive) * 1.6]
      sy = logarithmic(dy, [bottom, ROOM.top])
      ys = powersOfTen(dy)
      if (ys.length < 2) ys = ticks(dy, 4)
    } else {
      const dy = range([...all, ...(p.rulers ?? []).map((r) => r.value)], p.zero)
      sy = linear(dy, [bottom, ROOM.top])
      ys = ticks(dy, height < 160 ? 3 : 5)
    }
    const pad = p.logX || series.some((s) => s.dots) ? 14 : 0
    const sx = (p.logX ? logarithmic : linear)(dx, [ROOM.left + pad, right - pad])
    const wanted = Math.max(3, Math.floor((right - ROOM.left) / 90))
    return { sx, sy, xs: (p.xTicks ?? ((d, w) => (p.logX ? x : ticks(d, w))))(dx, wanted), ys }
  }, [x, series, right, bottom, height, p.logX, p.logY, p.zero, p.rulers, p.xTicks])

  const move = (e: PointerEvent<SVGSVGElement>) => {
    const box = e.currentTarget.getBoundingClientRect()
    setHover(nearest(x, sx.back(e.clientX - box.left)))
  }
  const press = (e: KeyboardEvent) => {
    const by = { ArrowLeft: -1, ArrowRight: 1, PageDown: -10, PageUp: 10 }[e.key]
    if (e.key === 'Enter' && hover !== null) p.onPick?.(x[hover])
    if (by === undefined) return
    e.preventDefault()
    setHover((h) => Math.min(x.length - 1, Math.max(0, (h ?? (by > 0 ? -1 : x.length)) + by)))
  }

  const lines = series.map((s) => {
    const points: [number, number][] = []
    s.values.forEach((v, i) => {
      if (v === null) return
      const px = sx(x[i])
      if (s.steps && points.length) points.push([px, points[points.length - 1][1]])
      points.push([px, sy(v)])
    })
    return points
  })
  const zeroY = !p.logY && sy.back(bottom) <= 0 && sy.back(ROOM.top) >= 0 ? sy(0) : bottom
  const every = p.tableEvery ?? Math.max(1, Math.ceil(x.length / 60))
  const table: TableData = {
    head: [p.label, ...series.flatMap((s) => [s.name, ...(s.errors ? ['± (95%)'] : [])]), ...(p.rulers ?? []).map((r) => r.name)],
    rows: x.flatMap((v, i) => i % every ? [] : [[xText(v), ...series.flatMap((s) => [s.values[i] === null ? '' : yText(s.values[i]!), ...(s.errors ? [s.errors[i] === null ? '' : yText(s.errors[i]!)] : [])]), ...(p.rulers ?? []).map((r) => yText(r.value))]]),
  }
  const keys: Key[] = series.map((s) => ({ name: s.name, color: s.color, mark: s.dash ? 'dash' : 'line' }))
  const hx = hover === null ? 0 : sx(x[hover])

  return (
    <Frame title={p.title} note={p.note} keys={keys} table={table}>
      <div ref={ref} className="relative" style={{ height }}>
        <svg width={width} height={height} className="chart absolute inset-0 touch-pan-y select-none" role="img" tabIndex={0}
          aria-label={`${p.title}. Use the arrow keys to read values.`}
          onPointerMove={move} onPointerDown={move} onPointerLeave={() => setHover(null)} onBlur={() => setHover(null)} onKeyDown={press}
          onClick={(e) => p.onPick?.(x[nearest(x, sx.back(e.clientX - e.currentTarget.getBoundingClientRect().left))])}>
          {ys.map((y) => (
            <g key={y}>
              <line x1={ROOM.left} x2={right} y1={sy(y)} y2={sy(y)} className="grid-line" />
              <text x={ROOM.left - 8} y={sy(y) + 4} textAnchor="end">{yTick(y)}</text>
            </g>
          ))}
          <line x1={ROOM.left} x2={right} y1={zeroY} y2={zeroY} className="axis-line" />
          {xs.map((v, i) => {
            const px = sx(v)
            if (i && px - sx(xs[i - 1]) < 26) return null
            return <text key={v} x={px} y={height - 8} textAnchor={px < ROOM.left + 4 ? 'start' : px > right - 6 ? 'end' : 'middle'}>{xText(v)}</text>
          })}
          {p.rulers?.map((r) => (
            <g key={r.name}>
              <line x1={ROOM.left} x2={right} y1={sy(r.value)} y2={sy(r.value)} className="ruler" />
              <text x={right} y={sy(r.value) - 6} textAnchor="end">{r.name} {yText(r.value)}</text>
            </g>
          ))}
          {p.marks?.map((m) => (
            <g key={m.name}>
              <line x1={sx(m.x)} x2={sx(m.x)} y1={ROOM.top} y2={bottom} className="ruler" />
              <text x={sx(m.x) + (sx(m.x) > right - 90 ? -6 : 6)} y={ROOM.top + 10} textAnchor={sx(m.x) > right - 90 ? 'end' : 'start'}>{m.name}</text>
            </g>
          ))}
          {series.map((s, i) => lines[i].length > 0 && (
            <g key={s.name}>
              {s.area && <path d={`${path(lines[i])}L${lines[i].at(-1)![0]} ${zeroY}L${lines[i][0][0]} ${zeroY}Z`} fill={s.color} opacity="0.1" />}
              <path d={path(lines[i])} className="line" stroke={s.color} strokeDasharray={s.dash ? '5 4' : undefined} />
              {s.errors?.map((e, j) => e !== null && s.values[j] !== null && (
                <line key={j} x1={sx(x[j])} x2={sx(x[j])} y1={sy(Math.max(s.values[j]! - e, p.logY ? s.values[j]! / 5 : -Infinity))} y2={sy(s.values[j]! + e)} stroke={s.color} strokeWidth="1.5" />
              ))}
              {s.dots && s.values.map((v, j) => v !== null && <circle key={j} cx={sx(x[j])} cy={sy(v)} r="4.5" fill={s.color} stroke="var(--card)" strokeWidth="2" />)}
            </g>
          ))}
          {p.at != null && <line x1={sx(p.at)} x2={sx(p.at)} y1={ROOM.top} y2={bottom} stroke="var(--signal)" strokeWidth="2" />}
          {hover !== null && (
            <g pointerEvents="none">
              <line x1={hx} x2={hx} y1={ROOM.top} y2={bottom} className="crosshair" />
              {series.map((s) => s.values[hover] !== null && <circle key={s.name} cx={hx} cy={sy(s.values[hover]!)} r="4.5" fill={s.color} stroke="var(--card)" strokeWidth="2" />)}
            </g>
          )}
        </svg>
        {hover !== null && (
          <Tip x={hx} width={width}>
            <p className="num mb-1 text-muted-foreground">{p.label} {xText(x[hover])}</p>
            {series.map((s) => s.values[hover] !== null && (
              <p key={s.name} className="flex items-center gap-2 whitespace-nowrap">
                <span className="h-0.5 w-3" style={{ background: s.color }} />
                <strong className="num">{yText(s.values[hover]!)}</strong>
                <span className="text-muted-foreground">{s.name}</span>
              </p>
            ))}
          </Tip>
        )}
      </div>
    </Frame>
  )
}

export function Tip({ x, width, children }: { x: number; width: number; children: ReactNode }) {
  const left = x > width / 2
  return (
    <div role="status" className="pointer-events-none absolute top-2 z-10 rounded-md border border-input bg-popover px-3 py-2 text-xs shadow-[0_6px_18px_-6px_rgb(0_0_0/0.3)]"
      style={{ [left ? 'right' : 'left']: (left ? width - x : x) + 12, transition: calm() ? 'none' : 'opacity 0.1s' }}>
      {children}
    </div>
  )
}
