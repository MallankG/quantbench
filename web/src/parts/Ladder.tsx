import type { Book } from '@/api/types'
import { clock, count, dollars, seconds } from '@/lib/format'
import { Term } from './Term'

// The order book: sellers on top, buyers below, the best prices in the middle.
export function Ladder({ book, levels = 6 }: { book: Book; levels?: number }) {
  const asks = book.asks.slice(0, levels)
  const bids = book.bids.slice(0, levels)
  const most = Math.max(...asks.map((l) => l[1]), ...bids.map((l) => l[1]), 1)
  const row = (side: 'buy' | 'sell') => ([price, qty, orders]: [number, number, number]) => (
    <tr key={price} className="num">
      <td className={`w-20 py-1 font-semibold ${side === 'buy' ? 'text-buy-text' : 'text-sell-text'}`}>{dollars(price)}</td>
      <td className="relative py-1 pr-2 text-right">
        <span aria-hidden="true" className="absolute inset-y-px left-0 opacity-20" style={{ width: `${(qty / most) * 100}%`, background: `var(--${side})` }} />
        <span className="relative">{count(qty)}</span>
      </td>
      <td className="w-16 py-1 text-right text-muted-foreground">{orders}</td>
    </tr>
  )
  const spread = asks.length && bids.length ? asks[0][0] - bids[0][0] : null
  const last = typeof book.last_trade === 'number' ? book.last_trade : (book.last_trade?.price ?? null)
  return (
    <div>
      <p className="mb-3 text-sm font-semibold"><Term word="order-book">Order book</Term> at <span className="num">{clock(seconds(book.ts), true)}</span></p>
      <table className="narrow w-full text-[15px]">
        <thead><tr className="border-b border-foreground/60 text-xs text-muted-foreground"><th scope="col" className="pb-1 text-left font-medium">Price</th><th scope="col" className="pb-1 pr-2 text-right font-medium">Shares waiting</th><th scope="col" className="pb-1 text-right font-medium">Orders</th></tr></thead>
        <tbody>{[...asks].reverse().map(row('sell'))}</tbody>
        <tbody>
          <tr><td colSpan={3} className="num border-y py-1.5 text-xs text-muted-foreground">
            {spread === null ? 'One side is empty' : <><Term word="spread">Spread</Term> {dollars(spread)}</>}{last !== null && <> · last trade {dollars(last)}</>}{!book.trading && ' · trading is paused'}
          </td></tr>
        </tbody>
        <tbody>{bids.map(row('buy'))}</tbody>
      </table>
      <p className="mt-3 text-xs text-muted-foreground"><span className="text-sell-text">Red</span>: people who want to sell. <span className="text-buy-text">Blue</span>: people who want to buy.</p>
    </div>
  )
}
