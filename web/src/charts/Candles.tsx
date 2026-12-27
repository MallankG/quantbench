import { useMemo, useState } from 'react'
import type { Candle } from '@/api/types'
import { clock, count, dollars, seconds, short } from '@/lib/format'
import { Frame } from './Frame'
import { Tip } from './Plot'
import { clockTicks, linear, nearest, range, ticks } from './scale'
import { useWidth } from './useWidth'

const ROOM = { top: 10, right: 12, bottom: 26, left: 54 }
const HEIGHT = 400
const VOLUME = 46

// One candle per time bucket: the thin line runs from the lowest to the highest
// price, the thick part from the first to the last. Click one to choose a time.
export function Candles({ title, candles, at, onPick }: { title: string; candles: Candle[]; at: number; onPick: (s: number) => void }) {
  const [ref, width] = useWidth<HTMLDivElement>()
  const [hover, setHover] = useState<number | null>(null)
  const t = useMemo(() => candles.map((c) => seconds(c.t)), [candles])
  const step = t.length > 1 ? t[1] - t[0] : 60
  const right = width - ROOM.right
  const bottom = HEIGHT - ROOM.bottom
  const floor = bottom - VOLUME - 10
  const sx = linear([t[0], (t.at(-1) ?? 0) + step], [ROOM.left, right])
  const dy = range(candles.flatMap((c) => [c.l, c.h]))
  const sy = linear(dy, [floor, ROOM.top])
  const sv = linear([0, Math.max(...candles.map((c) => c.v), 1)], [0, VOLUME])
  const slot = (right - ROOM.left) / candles.length
  const body = Math.max(1, Math.min(slot - 2, 12))
  const pick = (px: number) => nearest(t, sx.back(px) - step / 2)
  const c = hover === null ? null : candles[hover]
  return (
    <Frame title={title} note="click a time to see its order book" table={{
      head: ['Time', 'First', 'Highest', 'Lowest', 'Last', 'Shares'],
      rows: candles.map((k, i) => [clock(t[i]), dollars(k.o), dollars(k.h), dollars(k.l), dollars(k.c), count(k.v)]),
    }}>
      <div ref={ref} className="relative" style={{ height: HEIGHT }}>
        <svg width={width} height={HEIGHT} className="chart absolute inset-0 cursor-crosshair touch-pan-y select-none" role="img" tabIndex={0} aria-label={`${title}. Use the arrow keys to move the chosen time.`}
          onPointerMove={(e) => setHover(pick(e.clientX - e.currentTarget.getBoundingClientRect().left))} onPointerLeave={() => setHover(null)}
          onClick={(e) => onPick(t[pick(e.clientX - e.currentTarget.getBoundingClientRect().left)])}
          onKeyDown={(e) => {
            const by = { ArrowLeft: -1, ArrowRight: 1 }[e.key]
            if (!by) return
            e.preventDefault()
            onPick(t[Math.min(t.length - 1, Math.max(0, nearest(t, at) + by))])
          }}>
          {ticks(dy, 5).map((y) => (
            <g key={y}>
              <line x1={ROOM.left} x2={right} y1={sy(y)} y2={sy(y)} className="grid-line" />
              <text x={ROOM.left - 8} y={sy(y) + 4} textAnchor="end">{dollars(y)}</text>
            </g>
          ))}
          {clockTicks([t[0], (t.at(-1) ?? 0) + step], Math.max(3, Math.floor((right - ROOM.left) / 80))).map((s) => <text key={s} x={sx(s)} y={HEIGHT - 8} textAnchor={sx(s) < ROOM.left + 4 ? 'start' : sx(s) > right - 6 ? 'end' : 'middle'}>{clock(s)}</text>)}
          <text x={ROOM.left - 8} y={bottom - 2} textAnchor="end">Shares</text>
          <line x1={ROOM.left} x2={right} y1={bottom} y2={bottom} className="axis-line" />
          {candles.map((k, i) => {
            const x = sx(t[i] + step / 2)
            const color = k.c >= k.o ? 'var(--buy)' : 'var(--sell)'
            return (
              <g key={i} opacity={hover === null || hover === i ? 1 : 0.75}>
                <rect x={x - body / 2} width={body} y={bottom - sv(k.v)} height={sv(k.v)} rx="1" fill="var(--axis)" />
                <line x1={x} x2={x} y1={sy(k.h)} y2={sy(k.l)} stroke={color} strokeWidth="1.5" />
                <rect x={x - body / 2} width={body} y={sy(Math.max(k.o, k.c))} height={Math.max(1.5, Math.abs(sy(k.o) - sy(k.c)))} rx="1" fill={color} />
              </g>
            )
          })}
          {at >= t[0] && <line x1={sx(at + step / 2)} x2={sx(at + step / 2)} y1={ROOM.top} y2={bottom} stroke="var(--signal)" strokeWidth="2" />}
        </svg>
        {c && (
          <Tip x={sx(t[hover!] + step / 2)} width={width}>
            <p className="num mb-1 text-muted-foreground">{clock(t[hover!])}</p>
            <p><strong className="num">{dollars(c.c)}</strong> <span className="text-muted-foreground">last</span></p>
            <p className="num text-muted-foreground">{dollars(c.l)} to {dollars(c.h)}</p>
            <p className="num text-muted-foreground">{short(c.v)} shares</p>
          </Tip>
        )}
      </div>
    </Frame>
  )
}
