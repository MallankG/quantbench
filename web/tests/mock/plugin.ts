// Puts the mock behind /api while developing or testing.
// MOCK_SLEEP=n: the first n requests fail, as if the server had to wake up.
import type { Connect, Plugin } from 'vite'
import { answer, Refusal } from './server.ts'

export function mockApi(): Plugin {
  let asleep = Number(process.env.MOCK_SLEEP ?? 0)
  const handle: Connect.NextHandleFunction = (req, res, next) => {
    if (!req.url?.startsWith('/api/')) return next()
    const send = (status: number, json: unknown) => { res.statusCode = status; res.setHeader('Content-Type', 'application/json'); res.end(JSON.stringify(json)) }
    let text = ''
    req.on('data', (c) => { text += c })
    req.on('end', () => {
      if (asleep > 0) { asleep--; res.statusCode = 503; return res.end('waking up') }
      try { send(200, answer(req.method ?? 'GET', req.url!, text ? JSON.parse(text) : undefined)) } catch (e) {
        if (!(e instanceof Refusal)) return send(500, { error: { code: 'mock', message: String(e) } })
        send(e.status, { error: { code: e.code, message: e.message, ...(e.choices && { choices: e.choices }) } })
      }
    })
  }
  return { name: 'mock-api', configureServer: (s) => { s.middlewares.use(handle) }, configurePreviewServer: (s) => { s.middlewares.use(handle) } }
}
