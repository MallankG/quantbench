import { useId, type ReactNode } from 'react'
import { NativeSelect, NativeSelectOption } from '@/components/ui/native-select'
import { Slider } from '@/components/ui/slider'
import { ToggleGroup, ToggleGroupItem } from '@/components/ui/toggle-group'
import { cn } from '@/lib/utils'

const labelStyle = 'text-sm font-medium'

export function SliderField({ label, name, value, min, max, step, text, hint, onChange }: { label: ReactNode; name: string; value: number; min: number; max: number; step: number; text: string; hint?: ReactNode; onChange: (v: number) => void }) {
  return (
    <div className="min-w-0">
      <div className="flex items-baseline justify-between gap-3">
        <span className={labelStyle}>{label}</span>
        <output className="num text-sm font-semibold">{text}</output>
      </div>
      <Slider aria-label={name} aria-valuetext={text} value={[value]} min={min} max={max} step={step} onValueChange={([v]) => onChange(v)} />
      {hint && <p className="-mt-1 text-xs text-muted-foreground">{hint}</p>}
    </div>
  )
}

export interface Choice<T extends string = string> { value: T; name: string }
export function SelectField<T extends string>({ label, value, choices, onChange, className, hidden }: { label: string; value: T; choices: Choice<T>[]; onChange: (v: T) => void; className?: string; hidden?: boolean }) {
  const id = useId()
  return (
    <div className={cn('min-w-0 [&_[data-slot=native-select-wrapper]]:w-full max-sm:[&_[data-slot=native-select-icon]]:right-2', className)}>
      <label htmlFor={id} className={hidden ? 'sr-only' : cn(labelStyle, 'mb-1.5 block')}>{label}</label>
      <NativeSelect id={id} value={value} onChange={(e) => onChange(e.target.value as T)} className="bg-card max-sm:h-11 max-sm:pr-7 max-sm:pl-2.5 max-sm:text-base">
        {choices.map((c) => <NativeSelectOption key={c.value} value={c.value}>{c.name}</NativeSelectOption>)}
      </NativeSelect>
    </div>
  )
}

export function PickField<T extends string>({ label, name, value, choices, onChange }: { label: ReactNode; name: string; value: T; choices: Choice<T>[]; onChange: (v: T) => void }) {
  return (
    <div className="min-w-0">
      <span className={cn(labelStyle, 'mb-1.5 block')}>{label}</span>
      <ToggleGroup aria-label={name} value={value} onValueChange={(v) => onChange(v as T)} className="flex w-full">
        {choices.map((c) => <ToggleGroupItem key={c.value} value={c.value}>{c.name}</ToggleGroupItem>)}
      </ToggleGroup>
    </div>
  )
}

export function Stat({ label, value, note, tone }: { label: ReactNode; value: string; note?: ReactNode; tone?: 'miss' | 'good' }) {
  return (
    <div className="min-w-0 border-l-2 border-border pl-3.5">
      <dt className="text-sm text-muted-foreground">{label}</dt>
      <dd className={cn('mt-0.5 text-2xl font-semibold tracking-tight', tone === 'miss' && 'text-miss', tone === 'good' && 'text-good')}>{value}</dd>
      {note && <dd className="mt-0.5 text-xs text-muted-foreground">{note}</dd>}
    </div>
  )
}
