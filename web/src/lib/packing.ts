// The idea behind the compression, done for real on a handful of numbers.
export interface Packed {
  first: number
  changes: number[] // each value minus the one before
  smallest: number
  rests: number[] // the changes minus the smallest change
  bits: number // what the largest rest needs
}
export const bitsFor = (n: number) => (n === 0 ? 0 : Math.floor(Math.log2(n)) + 1)

export function pack(values: number[]): Packed {
  const changes = values.slice(1).map((v, i) => v - values[i])
  const smallest = Math.min(...changes)
  const rests = changes.map((c) => c - smallest)
  return { first: values[0], changes, smallest, rests, bits: bitsFor(Math.max(...rests)) }
}
export function unpack(p: Packed) {
  const out = [p.first]
  for (const r of p.rests) out.push(out[out.length - 1] + r + p.smallest)
  return out
}
// The highest bit first.
export const bitsOf = (n: number, width: number) => Array.from({ length: width }, (_, i) => Number((BigInt(n) >> BigInt(width - 1 - i)) & 1n))

// Event times in nanoseconds since midnight. `unevenness` from 0 to 1 is how
// much the gaps between them differ.
const noise = [0.42, 0.11, 0.87, 0.3, 0.64, 0.05, 0.96]
export function eventTimes(unevenness: number) {
  const out = [34_867_000_120_000]
  for (const n of noise) out.push(out[out.length - 1] + 21_000 + Math.round(n * 40_000 * 32 ** (unevenness * 2 - 1)))
  return out
}

// A made-up day in blocks: more happens after the opening and before the close,
// so blocks at those times cover fewer minutes.
export const OPEN = 9.5 * 3600
export const CLOSE = 16 * 3600
export function blockTimes(count: number) {
  const busy = (x: number) => 1 + 3.2 * Math.exp(-x * 7) + 1.6 * Math.exp(-(1 - x) * 9)
  const steps = 2000
  let total = 0
  for (let i = 0; i < steps; i++) total += busy((i + 0.5) / steps)
  const edges = [OPEN]
  let sum = 0
  for (let i = 0; i < steps; i++) {
    sum += busy((i + 0.5) / steps)
    if (sum >= (total * edges.length) / count && edges.length < count) edges.push(OPEN + ((i + 1) / steps) * (CLOSE - OPEN))
  }
  edges.push(CLOSE)
  return edges.slice(0, -1).map((from, i) => ({ from, to: edges[i + 1] }))
}
export const touches = (b: { from: number; to: number }, from: number, to: number) => b.from < to && b.to > from
