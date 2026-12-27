import { count, figures, fixed } from './format'

// More digits than the error allows would only look exact: 0.037 ± 0.010, not 0.037022 ± 0.010.
const placesOf = (error: number) => Math.min(Math.max(1 - Math.floor(Math.log10(error)), 0), 12)

// A measured number with its unit: "$4.478", "64.6%", "2.3 billion a second".
export function valueText(v: { value: number; error?: number | null; note?: string | null }, unit: string, digits?: number) {
  const few = v.note?.match(/^\d[\d,]* of \d[\d,]*\b/)
  if (few && unit === 'percent') return few[0] // "2 of 2" says more than "100%"
  if (unit === 'yes or no') return v.value ? 'yes' : 'no'
  const whole = Number.isInteger(v.value) && Math.abs(v.value) < 1e6
  const text = whole ? count(v.value) : v.error && digits === undefined ? fixed(v.value, placesOf(v.error)) : figures(v.value, digits ?? (Math.abs(v.value) >= 1000 ? 6 : 5))
  const error = v.error ? ` ± ${fixed(v.error, placesOf(v.error))}` : ''
  if (/^dollars?$/.test(unit)) return `${text.startsWith('−') ? '−$' : '$'}${text.replace('−', '')}${error}`
  if (/^(percent|%)$/.test(unit)) return `${text}%${error}`
  if (/^(x|times)$/.test(unit)) return `${text}×${error}`
  const short = { microseconds: 'µs', nanoseconds: 'ns' }[unit] ?? unit
  return `${text}${error}${short ? ` ${short}` : ''}`
}
