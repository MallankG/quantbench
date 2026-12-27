import { afterEach, beforeEach, expect, it, vi } from 'vitest'

const json = (body: unknown, status = 200) => new Response(JSON.stringify(body), { status, headers: { 'content-type': 'application/json' } })
let client: typeof import('@/api/client')

beforeEach(async () => { vi.useFakeTimers(); vi.resetModules(); client = await import('@/api/client') })
afterEach(() => { vi.useRealTimers(); vi.unstubAllGlobals() })

it('waits for a server that wakes up', async () => {
  const seen: string[] = []
  client.onServerState(() => seen.push(client.serverState().phase))
  const fetch = vi.fn().mockResolvedValueOnce(new Response('', { status: 503 })).mockRejectedValueOnce(new TypeError('no network')).mockResolvedValue(json({ ok: true }))
  vi.stubGlobal('fetch', fetch)
  const answer = client.call({ path: '/health' })
  await vi.runAllTimersAsync()
  expect(await answer).toEqual({ ok: true })
  expect(fetch).toHaveBeenCalledTimes(3)
  expect(seen).toEqual(['waking', 'waking', 'live'])
})

it('gives up in the end, and is quick to say so afterwards', async () => {
  const fetch = vi.fn().mockRejectedValue(new TypeError('no network'))
  vi.stubGlobal('fetch', fetch)
  const first = client.call({ path: '/health' }).catch((e) => e)
  await vi.runAllTimersAsync()
  expect(await first).toBeInstanceOf(client.Unavailable)
  expect(client.serverState().phase).toBe('down')
  const tries = fetch.mock.calls.length
  expect(tries).toBe(7)
  await client.call({ path: '/health' }).catch(() => {})
  expect(fetch).toHaveBeenCalledTimes(tries + 1)
})

it('passes on a refusal at once, with the valid choices', async () => {
  const fetch = vi.fn().mockResolvedValue(json({ error: { code: 'unknown_column', message: 'No column x.', choices: ['bid', 'ask'] } }, 400))
  vi.stubGlobal('fetch', fetch)
  const e = await client.call({ path: '/query', body: {} }).catch((x) => x)
  expect(e).toBeInstanceOf(client.Refused)
  expect(e).toMatchObject({ code: 'unknown_column', choices: ['bid', 'ask'] })
  expect(fetch).toHaveBeenCalledTimes(1)
  expect(client.serverState().phase).toBe('live')
})

it('does not take the page of a static host for an answer', async () => {
  vi.stubGlobal('fetch', vi.fn().mockResolvedValue(new Response('<!doctype html>', { headers: { 'content-type': 'text/html' } })))
  const e = client.call({ path: '/health' }).catch((x) => x)
  await vi.runAllTimersAsync()
  expect(await e).toBeInstanceOf(client.Unavailable)
})

it('does not call a server that is only busy asleep or dead', async () => {
  const seen: string[] = []
  client.onServerState(() => seen.push(client.serverState().phase))
  vi.stubGlobal('fetch', vi.fn(async () => json({ error: { code: 'busy', message: 'Many visitors at once.' } }, 503)))
  const e = client.call({ path: '/price', body: {} }).catch((x) => x)
  await vi.runAllTimersAsync()
  expect(await e).toBeInstanceOf(client.Unavailable)
  expect(seen).toEqual(['live'])
})

it('does not call the server asleep because a slow answer was dropped', async () => {
  const seen: string[] = []
  client.onServerState(() => seen.push(client.serverState().phase))
  // The first lines of the answer are there, and the rest is still on its way.
  vi.stubGlobal('fetch', vi.fn(async (_: string, o: RequestInit) => new Response(
    new ReadableStream({ start: (c) => o.signal!.addEventListener('abort', () => c.error(o.signal!.reason)) }), { headers: { 'content-type': 'application/json' } })))
  const stop = new AbortController()
  const e = client.call({ path: '/health' }, stop.signal).catch((x) => x)
  await vi.advanceTimersByTimeAsync(10)
  stop.abort()
  await vi.runAllTimersAsync()
  expect(await e).toMatchObject({ name: 'AbortError' })
  expect(seen).toEqual([])
})

it('stops at once when nobody needs the answer any more', async () => {
  vi.stubGlobal('fetch', vi.fn().mockRejectedValue(new TypeError('no network')))
  const stop = new AbortController()
  const e = client.call({ path: '/health' }, stop.signal).catch((x) => x)
  await vi.advanceTimersByTimeAsync(100)
  stop.abort()
  expect(await e).toMatchObject({ name: 'AbortError' })
})
