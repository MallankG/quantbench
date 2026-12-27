import { count, figures } from './format'

// A measured number with its unit: "$4.478", "64.6%", "2.3 billion a second".
export function valueText(v: { value: number; error?: number | null }, unit: string, digits?: number) {
  const whole = Number.isInteger(v.value) && Math.abs(v.value) < 1e6
  const text = whole ? count(v.value) : figures(v.value, digits ?? (Math.abs(v.value) >= 1000 ? 6 : 5))
  const error = v.error ? ` ± ${figures(v.error, 2)}` : ''
  if (/^dollars?$/.test(unit)) return `${text.startsWith('−') ? '−$' : '$'}${text.replace('−', '')}${error}`
  if (/^(percent|%)$/.test(unit)) return `${text}%${error}`
  if (/^(x|times)$/.test(unit)) return `${text}×${error}`
  return `${text}${error}${unit ? ` ${unit}` : ''}`
}
