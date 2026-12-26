import { useState } from 'react'
import { Check, Copy } from 'lucide-react'
import { Button } from '@/components/ui/button'
import type { Plan } from '@/api/types'

// Short lists and small objects stay on one line, so that a plan is easy to read.
export function pretty(value: unknown, indent = ''): string {
  const flat = JSON.stringify(value)
  if (value === null || typeof value !== 'object') return flat
  const spaced = flat.replaceAll('":', '": ').replaceAll(',"', ', "').replaceAll(',{', ', {')
  if (indent && spaced.length + indent.length < 62) return spaced
  const inner = `${indent}  `
  return Array.isArray(value)
    ? `[\n${value.map((v) => inner + pretty(v, inner)).join(',\n')}\n${indent}]`
    : `{\n${Object.entries(value).map(([k, v]) => `${inner}"${k}": ${pretty(v, inner)}`).join(',\n')}\n${indent}}`
}

export function PlanView({ plan }: { plan: Plan }) {
  const [copied, setCopied] = useState(false)
  const text = pretty(plan)
  const copy = async () => {
    try { await navigator.clipboard.writeText(text) } catch { return } // not allowed: nothing to say, the text is right there
    setCopied(true)
    setTimeout(() => setCopied(false), 1500)
  }
  return (
    <div className="relative rounded-md bg-well">
      <Button variant="ghost" size="icon" className="absolute top-1 right-1" aria-label={copied ? 'Copied' : 'Copy the plan'} onClick={() => void copy()}>{copied ? <Check /> : <Copy />}</Button>
      <pre tabIndex={0} aria-label="The query plan" className="overflow-x-auto p-4 pr-11 font-mono text-[12.5px] leading-relaxed">
        {text.split('\n').map((line, i) => {
          const m = /^(\s*)("[^"]+":)(.*)$/.exec(line)
          return <span key={i} className="block">{m ? <>{m[1]}<span className="text-primary">{m[2]}</span>{m[3]}</> : line}</span>
        })}
      </pre>
    </div>
  )
}
