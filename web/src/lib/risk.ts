// The checks of le::RiskGate, in the same order and with its normal limits. The
// first one that fails decides. This copy only runs the example on the AI page.
export const limits = { orderSize: 1000, position: 2000, collar: 2, burst: 100 }
export interface Order { buy: boolean; shares: number; away: number; held: number; burst: number; killed: boolean }
export type Check = 'kill' | 'size' | 'position' | 'price' | 'pace'

export function checks(o: Order): { id: Check; ok: boolean }[] {
  const held = o.buy ? o.held : -o.held
  return [
    { id: 'kill', ok: !o.killed },
    { id: 'size', ok: o.shares > 0 && o.shares <= limits.orderSize },
    { id: 'position', ok: held + o.shares <= limits.position },
    { id: 'price', ok: Math.abs(o.away) <= limits.collar },
    { id: 'pace', ok: o.burst <= limits.burst },
  ]
}
export const refusedBy = (o: Order) => checks(o).find((c) => !c.ok)?.id ?? null
