const nf = (d: number) => new Intl.NumberFormat('en-US', { minimumFractionDigits: d, maximumFractionDigits: d })
export const fixed = (x: number, digits: number) => nf(digits).format(x).replace('-', '−')
export const count = (x: number) => fixed(Math.round(x), 0)
export const dollars = (x: number, digits = 2) => `${x < 0 ? '−' : ''}$${nf(digits).format(Math.abs(x))}`
export const signed = (x: number, digits = 2) => `${x > 0 ? '+' : x < 0 ? '−' : ''}$${nf(digits).format(Math.abs(x))}`
export const percent = (x: number, digits = 0) => `${fixed(x * 100, digits)}%`

// About `digits` figures that matter, without the e+07 of toPrecision.
export function figures(x: number, digits = 4) {
  if (x === 0) return '0'
  const size = Math.floor(Math.log10(Math.abs(x)))
  if (size >= digits) return count(x)
  const places = Math.min(Math.max(digits - 1 - size, 0), 13)
  return new Intl.NumberFormat('en-US', { maximumFractionDigits: places }).format(x).replace('-', '−')
}
export function short(x: number) {
  const a = Math.abs(x)
  const [n, unit] = a >= 1e9 ? [x / 1e9, 'B'] : a >= 1e6 ? [x / 1e6, 'M'] : a >= 1e4 ? [x / 1e3, 'K'] : [x, '']
  return figures(n, 3) + unit
}

// How long something took, in the unit that reads best.
export function took(micros: number) {
  if (micros < 1) return `${figures(micros * 1000, 3)} ns`
  if (micros < 1000) return `${figures(micros, 3)} µs`
  if (micros < 1e6) return `${figures(micros / 1000, 3)} ms`
  return `${figures(micros / 1e6, 3)} s`
}

// Times come as nanoseconds since midnight, or as text such as "09:31:00".
export function seconds(t: number | string): number {
  if (typeof t === 'number') return t / 1e9
  const [h, m, s = '0'] = t.split(':')
  return Number(h) * 3600 + Number(m) * 60 + Number(s)
}
export function clock(s: number, withSeconds = false) {
  const two = (n: number) => String(Math.floor(n)).padStart(2, '0')
  const text = `${two(s / 3600)}:${two((s % 3600) / 60)}`
  return withSeconds ? `${text}:${two(s % 60)}` : text
}
export const dayName = (iso: string) =>
  new Date(`${iso}T12:00:00Z`).toLocaleDateString('en-US', { day: 'numeric', month: 'long', year: 'numeric', timeZone: 'UTC' })
