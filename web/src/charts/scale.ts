// The small amount of maths behind the charts.
export type Scale = ((v: number) => number) & { back: (px: number) => number }

export function linear([a, b]: [number, number], [from, to]: [number, number]): Scale {
  const span = b - a || 1
  return Object.assign((v: number) => from + ((v - a) / span) * (to - from), {
    back: (px: number) => a + ((px - from) / (to - from || 1)) * span,
  })
}
export function logarithmic([a, b]: [number, number], range: [number, number]): Scale {
  const s = linear([Math.log10(a), Math.log10(b)], range)
  return Object.assign((v: number) => s(Math.log10(Math.max(v, 1e-300))), { back: (px: number) => 10 ** s.back(px) })
}

// Round steps: 1, 2 or 5 times a power of ten.
export function step(span: number, wanted: number) {
  const raw = span / Math.max(wanted, 1)
  const power = 10 ** Math.floor(Math.log10(raw))
  const n = raw / power
  return (n <= 1 ? 1 : n <= 2 ? 2 : n <= 5 ? 5 : 10) * power
}
export function ticks([a, b]: [number, number], wanted = 4) {
  if (!(b > a)) return [a]
  const s = step(b - a, wanted)
  const out = []
  for (let i = Math.ceil(a / s - 1e-9); i * s <= b + s * 1e-9; i++) out.push(Number((i * s).toPrecision(12)))
  return out
}
export function powersOfTen([a, b]: [number, number], most = 6) {
  const lo = Math.ceil(Math.log10(a) - 1e-9)
  const hi = Math.floor(Math.log10(b) + 1e-9)
  const every = Math.max(1, Math.ceil((hi - lo + 1) / most))
  const out = []
  for (let p = lo; p <= hi; p += every) out.push(10 ** p)
  return out
}
// A trading day reads best in half hours and hours.
export function clockTicks([a, b]: [number, number], wanted: number) {
  const steps = [60, 300, 600, 900, 1800, 3600, 7200]
  const s = steps.find((x) => (b - a) / x <= wanted) ?? 7200
  const out = []
  for (let t = Math.ceil(a / s) * s; t <= b; t += s) out.push(t)
  return out
}

// The range of the values with a little air, and zero in it if asked.
export function range(values: number[], zero = false): [number, number] {
  let lo = zero ? 0 : Infinity
  let hi = zero ? 0 : -Infinity
  for (const v of values) if (Number.isFinite(v)) { lo = Math.min(lo, v); hi = Math.max(hi, v) }
  if (lo > hi) return [0, 1]
  if (lo === hi) return lo === 0 ? [0, 1] : [lo - Math.abs(lo) * 0.01, hi + Math.abs(hi) * 0.01]
  const air = (hi - lo) * 0.06
  return [zero && lo === 0 ? 0 : lo - air, zero && hi === 0 ? 0 : hi + air]
}

export function nearest(xs: number[], x: number) {
  let lo = 0
  let hi = xs.length - 1
  while (hi - lo > 1) {
    const mid = (lo + hi) >> 1
    if (xs[mid] < x) lo = mid
    else hi = mid
  }
  return Math.abs(xs[lo] - x) <= Math.abs(xs[hi] - x) ? lo : hi
}

export const path = (points: [number, number][]) => points.map(([x, y], i) => `${i ? 'L' : 'M'}${x.toFixed(1)} ${y.toFixed(1)}`).join('')
