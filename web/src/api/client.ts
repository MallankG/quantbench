// Talks to the C++ server. The server sleeps when nobody visits, so the first
// request may have to wait for it. A request that never gets an answer ends in
// `Unavailable`; the page then shows a recorded example, and says so.

export class Refused extends Error {
  constructor(message: string, readonly code: string, readonly choices: string[] = []) { super(message) }
}
export class Unavailable extends Error {
  constructor(message: string, readonly busy = false) { super(message) } // busy: awake, but too many visitors at once
}

export type Phase = 'checking' | 'waking' | 'live' | 'down'
export interface ServerState { phase: Phase; since: number; tries: number }

const PAUSES_MS = [600, 1200, 2400, 4000, 6000, 8000]
export const LONGEST_WAIT_MS = PAUSES_MS.reduce((a, b) => a + b, 0)
const TIMEOUT_MS = 30_000

let state: ServerState = { phase: 'checking', since: Date.now(), tries: 0 }
const listeners = new Set<() => void>()
export const serverState = () => state
export function onServerState(f: () => void) {
  listeners.add(f)
  return () => { listeners.delete(f) }
}
function become(phase: Phase, tries = 0) {
  if (phase === state.phase && tries === state.tries) return
  state = { phase, tries, since: phase === state.phase ? state.since : Date.now() }
  listeners.forEach((f) => f())
}

const sleep = (ms: number, signal?: AbortSignal) =>
  new Promise<void>((done, stop) => {
    if (signal?.aborted) return stop(signal.reason)
    const t = setTimeout(done, ms)
    signal?.addEventListener('abort', () => { clearTimeout(t); stop(signal.reason) }, { once: true })
  })

export interface Call { path: string; body?: unknown }

// One try. Answers with the data, throws `Refused` when the server says no, and
// throws `Unavailable` when there was no proper answer.
async function once<T>({ path, body }: Call, signal?: AbortSignal): Promise<T> {
  const limit = AbortSignal.timeout(TIMEOUT_MS)
  let res: Response
  try {
    res = await fetch(`/api${path}`, {
      method: body === undefined ? 'GET' : 'POST',
      headers: body === undefined ? undefined : { 'Content-Type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body),
      signal: signal ? AbortSignal.any([signal, limit]) : limit,
    })
  } catch (e) {
    if (signal?.aborted) throw e
    throw new Unavailable('No answer from the server')
  }
  const json = res.headers.get('content-type')?.includes('json') ? await res.json().catch(() => null) : null
  signal?.throwIfAborted() // dropped halfway through the answer: that says nothing about the server
  if (res.ok && json !== null) return json as T
  if (json?.error?.message && res.status < 500 && res.status !== 429)
    throw new Refused(String(json.error.message), String(json.error.code ?? 'refused'), (json.error.choices ?? []).map(String))
  throw new Unavailable(`The server answered with status ${res.status}`, json?.error?.code === 'busy')
}

export async function call<T>(request: Call, signal?: AbortSignal): Promise<T> {
  // Once the server was found to be down, one try is enough: nobody should wait
  // half a minute for every click. The status line offers to wake it again.
  const pauses = state.phase === 'down' ? [] : PAUSES_MS
  for (let i = 0; ; i++) {
    try {
      const answer = await once<T>(request, signal)
      become('live')
      return answer
    } catch (e) {
      if (e instanceof Refused) become('live')
      if (!(e instanceof Unavailable)) throw e
      if (e.busy) become('live')
      if (i >= pauses.length) { if (!e.busy) become('down'); throw e }
      if (!e.busy) become('waking', i + 1)
      await sleep(pauses[i], signal)
    }
  }
}

export function wake() {
  become('checking')
  return call<unknown>({ path: '/health' }).catch(() => undefined)
}
