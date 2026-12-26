import { useState } from 'react'
import { remember } from './store'

// public/theme.js sets the first theme before anything is drawn.
export function useTheme() {
  const [dark, setDark] = useState(() => document.documentElement.classList.contains('dark'))
  const flip = () => {
    const next = !dark
    document.documentElement.classList.toggle('dark', next)
    document.querySelector('meta[name="theme-color"]')?.setAttribute('content', next ? '#0a1212' : '#eef2f1')
    remember('theme', next ? 'dark' : 'light')
    setDark(next)
  }
  return [dark, flip] as const
}
