import type { Box } from './layout'
import { example, type PartId } from './system'

const PRICE_AT = 32 // the last four of the 36 bytes
const fields = [['what', 'new order'], ['time', '09:41:07'], ['side', 'buy'], ['shares', '100'], ['stock', 'BOLT'], ['price', '$42.61']]
// How far each column is filled, and which of its rows is our message.
const columns = [[14, 9, 14, 11, 14], [10, 14, 8, 12, 9], [6, 5, 7, 6, 5], [12, 10, 9, 12, 11], [8, 9, 8, 7, 9]]
const names = ['time', 'price', 'side', 'qty', 'type']

// The same message as bytes, as facts and as one row in the packed columns. Its
// price is amber in all three places.
export function Exhibits({ below }: { below: (id: PartId) => Box }) {
  const box = (id: PartId) => { const { x, y, w, h } = below(id); return { left: x, top: y, width: w, maxHeight: h } }
  const frame = 'absolute flex flex-col overflow-hidden border-l border-wire pl-3 text-xs'
  return (
    <div role="img" aria-label="One message in three forms: as 36 bytes, as facts such as a price of $42.61, and as one row of packed columns.">
      <div className={frame} style={box('feed')}>
        <p className="text-muted-foreground">arrives as 36 bytes</p>
        <p className="mt-2 grid grid-cols-6 gap-x-1 gap-y-1 font-mono text-[11px]">
          {example.map((b, i) => <span key={i} className={i >= PRICE_AT ? 'rounded-sm bg-signal text-center text-signal-ink' : 'text-center text-muted-foreground'}>{b.toString(16).padStart(2, '0')}</span>)}
        </p>
      </div>
      <div className={frame} style={box('reader')}>
        <p className="text-muted-foreground">becomes six facts</p>
        <p className="mt-2 grid grid-cols-[auto_1fr] gap-x-3 gap-y-1.5">
          {fields.map(([k, v]) => [<span key={k} className="text-muted-foreground">{k}</span>, <span key={v}><span className={k === 'price' ? 'num rounded-sm bg-signal px-1 text-signal-ink' : 'num'}>{v}</span></span>])}
        </p>
      </div>
      <div className={frame} style={box('database')}>
        <p className="text-muted-foreground">is one packed row</p>
        <div className="mt-2.5 grid grid-cols-[repeat(5,minmax(0,1fr))] gap-x-2">
          {names.map((name, c) => (
            <div key={name} className="grid gap-[3px]">
              {Array.from({ length: 12 }, (_, r) => (
                <span key={r} className={c === 1 && r === 6 ? 'h-[9px] rounded-[2px] bg-signal' : 'h-[9px] rounded-[2px] bg-s1'} style={{ width: `${(columns[c][(r * 3 + c) % 5] / 14) * 100}%`, opacity: c === 1 && r === 6 ? 1 : r === 6 ? 1 : 0.38 }} />
              ))}
              <span className="mt-1 text-[11px] text-muted-foreground">{name}</span>
            </div>
          ))}
        </div>
      </div>
    </div>
  )
}
