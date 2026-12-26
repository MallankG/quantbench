// A small binomial tree for the curve on the options page. The prices in the
// table come from the C++ engine; this one only draws the line under your finger.
import type { OptionInputs } from '@/api/types'

export const payoff = (o: Pick<OptionInputs, 'type' | 'strike'>, stock: number) => Math.max(o.type === 'call' ? stock - o.strike : o.strike - stock, 0)

export function treePrice(o: OptionInputs, steps = 200) {
  const dt = o.years / steps
  const up = Math.exp(o.vol * Math.sqrt(dt))
  const chance = (Math.exp((o.rate - o.dividend) * dt) - 1 / up) / (up - 1 / up)
  const discount = Math.exp(-o.rate * dt)
  const stock = (step: number, ups: number) => o.spot * up ** (2 * ups - step)
  const value = Array.from({ length: steps + 1 }, (_, i) => payoff(o, stock(steps, i)))
  for (let step = steps - 1; step >= 0; step--)
    for (let i = 0; i <= step; i++) {
      const wait = discount * (chance * value[i + 1] + (1 - chance) * value[i])
      value[i] = o.style === 'american' ? Math.max(wait, payoff(o, stock(step, i))) : wait
    }
  return value[0]
}
