import { useCallback, useEffect, useRef, useState, useSyncExternalStore } from 'react'
import { call, onServerState, Refused, serverState, Unavailable, type Call } from './client'

export const useServer = () => useSyncExternalStore(onServerState, serverState, serverState)

// A stored answer of the real server (or, while `sample` is true, made-up
// numbers in the right shape). `request` is what it answers.
export interface Recording<T> { sample: boolean; recorded: string; commit: string; request: Call; answer: T }

export interface Answer<T> {
  data: T | null
  from: 'live' | 'recorded' | 'sample' | null
  request: Call | null // what `data` answers
  busy: boolean
  refused: Refused | null
}
const nothing = { data: null, from: null, request: null, busy: false, refused: null }

type Load = () => Promise<{ default: unknown }>

// Asks the server, and falls back to the recording when it does not answer.
// The previous answer stays on the page until the next one is there.
export function useAnswer<T>(recording: Load) {
  const [answer, setAnswer] = useState<Answer<T>>(nothing)
  const running = useRef<AbortController | null>(null)
  const load = useRef(recording)

  const ask = useCallback(async (request: Call) => {
    running.current?.abort()
    const mine = (running.current = new AbortController())
    setAnswer((a) => ({ ...a, busy: true, refused: null }))
    try {
      const data = await call<T>(request, mine.signal)
      if (!mine.signal.aborted) setAnswer({ data, from: 'live', request, busy: false, refused: null })
    } catch (e) {
      if (mine.signal.aborted) return
      if (e instanceof Refused) return setAnswer((a) => ({ ...a, busy: false, refused: e }))
      if (!(e instanceof Unavailable)) throw e
      const r = await load.current().then((m) => m.default as Recording<T>, () => null) // offline, even this can be missing
      if (mine.signal.aborted) return
      if (!r) return setAnswer((a) => ({ ...a, busy: false }))
      setAnswer({ data: r.answer, from: r.sample ? 'sample' : 'recorded', request: r.request, busy: false, refused: null })
    }
  }, [])

  useEffect(() => () => running.current?.abort(), [])
  return [answer, ask] as const
}

// Asks at once, and again whenever the request changes (a little later, so that
// dragging a slider does not send a request for every step). `null`: not yet.
export function useLive<T>(request: Call | null, recording: Load, wait = 250) {
  const [answer, ask] = useAnswer<T>(recording)
  const text = request && JSON.stringify(request)
  const first = useRef(true)
  useEffect(() => {
    if (!text) return
    const t = setTimeout(() => void ask(JSON.parse(text)), first.current ? 0 : wait)
    first.current = false
    return () => clearTimeout(t)
  }, [text, ask, wait])
  const phase = useServer().phase
  // The server woke up while a recording was on show, or nothing at all: ask again.
  const before = useRef(phase)
  useEffect(() => {
    const woke = before.current !== phase && phase === 'live'
    before.current = phase
    if (text && woke && answer.from !== 'live' && !answer.busy && !answer.refused) void ask(JSON.parse(text))
  }, [phase]) // on purpose only when the server's state changes
  return [answer, ask] as const
}
