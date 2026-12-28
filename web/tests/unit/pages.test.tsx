// @vitest-environment jsdom
// Every page with the mock, without a browser: it renders, it reacts, it has no
// accessibility faults that can be seen without drawing it. The tests in
// tests/e2e check what needs a real browser: layout, contrast, focus.
import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react'
import axe from 'axe-core'
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { answer, Refusal } from '../mock/server'
import { fakeCurves, fakeResults } from '../fixtures'

const pages = ['', 'database', 'backtest', 'options', 'ai', 'scores', 'about']
const titles = ['Store the market', 'Tick database', 'Backtester', 'Options pricer', 'AI features', 'Scores', 'How it works']
let App: typeof import('../../src/App').App
let errors: ReturnType<typeof vi.spyOn>
let calls: { path: string; body: unknown }[]

function serve(up = true) {
  vi.stubGlobal('fetch', vi.fn(async (url: string, o: RequestInit = {}) => {
    if (!up) throw new TypeError('no network')
    const body = o.body ? JSON.parse(String(o.body)) : undefined
    calls.push({ path: url, body })
    const headers = { 'content-type': 'application/json' }
    try { return new Response(JSON.stringify(answer(o.method ?? 'GET', url, body)), { headers }) } catch (e) {
      const { status, code, message, choices } = e as Refusal
      return new Response(JSON.stringify({ error: { code, message, choices } }), { status, headers })
    }
  }))
}
async function open(page: string, guide = false) {
  if (!guide) localStorage.setItem('guide', 'seen')
  location.hash = `#/${page}`
  const view = render(<App />)
  await screen.findByRole('heading', { level: 1 }, { timeout: 5000 })
  return view
}

beforeEach(async () => {
  calls = []
  localStorage.clear()
  vi.resetModules()
  vi.stubGlobal('ResizeObserver', class { observe() {} unobserve() {} disconnect() {} })
  vi.stubGlobal('matchMedia', () => ({ matches: true }))
  vi.stubGlobal('scrollTo', () => {})
  Element.prototype.scrollIntoView = (() => Promise.resolve()) as never // what new browsers give back
  Element.prototype.hasPointerCapture = () => false
  // jsdom has no modal dialogs yet.
  HTMLDialogElement.prototype.showModal = function () { this.open = true }
  HTMLDialogElement.prototype.close = function () { this.open = false; this.dispatchEvent(new Event('close')) }
  errors = vi.spyOn(console, 'error')
  serve()
  App = (await import('../../src/App')).App
})
afterEach(() => { cleanup(); vi.unstubAllGlobals(); vi.restoreAllMocks() })

describe('every page', () => {
  it.each(pages.map((p, i) => [p || 'home', p, titles[i]]))('%s works with the server, without errors or accessibility faults', async (_, page, title) => {
    const { container } = await open(page)
    expect(screen.getByRole('heading', { level: 1 }).textContent).toContain(title)
    await waitFor(() => expect(screen.queryByText('Waiting for the server')).toBeNull(), { timeout: 5000 })
    await act(() => new Promise((f) => setTimeout(f, 700)))
    expect(screen.queryByText(/Placeholder, not measured|Recorded example/)).toBeNull()
    const { violations } = await axe.run(container, { rules: { 'color-contrast': { enabled: false } } })
    expect(violations.map((v) => `${v.id}: ${v.nodes[0].html}`)).toEqual([])
    expect(errors).not.toHaveBeenCalled()
  }, 20_000)
})

describe('a link to a part of a page', () => {
  it('can be left again for another page', async () => {
    await open('scores/option-prices')
    act(() => { location.hash = '#/about' })
    expect(await screen.findByRole('heading', { level: 1, name: 'How it works' }, { timeout: 5000 })).toBeTruthy()
    expect(errors).not.toHaveBeenCalled()
  }, 20_000)
})

describe('when the server does not answer', () => {
  it('says so and labels the example', async () => {
    serve(false)
    const client = await import('@/api/client')
    vi.useFakeTimers({ shouldAdvanceTime: true })
    localStorage.setItem('guide', 'seen')
    location.hash = '#/options'
    render(<App />)
    await vi.advanceTimersByTimeAsync(client.LONGEST_WAIT_MS + 3000)
    vi.useRealTimers()
    await waitFor(() => expect(screen.getAllByText(/Placeholder, not measured|Recorded example/).length).toBeGreaterThan(1))
    expect(screen.queryByText('Live answer')).toBeNull()
    expect(screen.getAllByText(/The server does not answer right now/).length).toBeGreaterThan(0)
  }, 20_000)

  async function openWithoutServer(page: string) {
    serve(false)
    const client = await import('@/api/client')
    vi.useFakeTimers({ shouldAdvanceTime: true })
    await open(page)
    await vi.advanceTimersByTimeAsync(client.LONGEST_WAIT_MS + 3000)
    await waitFor(() => expect(screen.getAllByText('Recorded example').length).toBeGreaterThan(0), { timeout: 5000 })
    vi.useRealTimers()
  }
  it('keeps the name of the recorded stock on the recorded prices', async () => {
    await openWithoutServer('database')
    fireEvent.change(screen.getAllByLabelText('Stock')[0], { target: { value: 'BOLT' } })
    await act(() => new Promise((f) => setTimeout(f, 600)))
    expect(screen.getAllByText('ACME, price through the day').length).toBeGreaterThan(0)
    expect(screen.queryByText('BOLT, price through the day')).toBeNull()
  }, 20_000)
  it('explains the recorded option, not the settings next to it', async () => {
    await openWithoutServer('options')
    expect(await screen.findByText('−0.698', undefined, { timeout: 5000 })).toBeTruthy() // delta of the recorded American put
    fireEvent.click(screen.getByRole('radio', { name: 'Last day' }))
    await act(() => new Promise((f) => setTimeout(f, 600)))
    expect(screen.getByText('−0.698')).toBeTruthy()
  }, 20_000)
  it('says which question a recorded answer belongs to', async () => {
    await openWithoutServer('ai')
    fireEvent.click(screen.getByRole('button', { name: /What did BOLT do/ }))
    expect(await screen.findByText(/It answers another question: "In which minute was the ACME spread the widest\?"/)).toBeTruthy()
  }, 20_000)
})

describe('the guide', () => {
  it('opens by itself once, walks through all pages and can be replayed', async () => {
    const { guideSteps } = await import('../../src/parts/Guide')
    await open('', true)
    const guide = () => screen.queryByRole('dialog', { name: 'Guide' })
    expect(within(guide()!).getByRole('heading').textContent).toBe(guideSteps[0].title)
    for (const step of guideSteps.slice(1)) {
      fireEvent.click(within(guide()!).getByRole('button', { name: /Show me around|Next/ }))
      expect(within(guide()!).getByRole('heading').textContent).toBe(step.title)
      await waitFor(() => expect(location.hash).toBe(step.page === 'home' ? '#/' : `#/${step.page}`))
      await waitFor(() => expect(document.getElementById(step.at), step.at).not.toBeNull(), { timeout: 5000 })
    }
    fireEvent.click(within(guide()!).getByRole('button', { name: 'Start' }))
    expect(guide()).toBeNull()
    cleanup()
    render(<App />)
    expect(guide()).toBeNull()
    fireEvent.click(screen.getByRole('button', { name: 'Guide' }))
    expect(guide()).not.toBeNull()
  }, 30_000)
  it('can be skipped at any step, and by keyboard', async () => {
    await open('', true)
    const dialog = screen.getByRole('dialog', { name: 'Guide' })
    fireEvent.keyDown(dialog, { key: 'ArrowRight' })
    fireEvent.keyDown(dialog, { key: 'ArrowRight' })
    expect(within(dialog).getByText(/2 of 8/)).toBeTruthy()
    fireEvent.keyDown(dialog, { key: 'ArrowLeft' })
    fireEvent.click(within(dialog).getByRole('button', { name: 'Skip' }))
    expect(screen.queryByRole('dialog', { name: 'Guide' })).toBeNull()
    expect(localStorage.getItem('guide')).toBe('seen')
  })
})

it('opens the guide by itself on the home page only: a link to another page must lead there', async () => {
  await open('scores', true)
  expect(screen.queryByRole('dialog', { name: 'Guide' })).toBeNull()
  expect(location.hash).toBe('#/scores')
})

describe('trying things', () => {
  it('shows the hedging numbers in percent of the option price, as the server sends them', async () => {
    await open('options')
    await screen.findByText(/Risk that is left/, undefined, { timeout: 5000 })
    const table = screen.getAllByRole('table', { hidden: true }).find((t) => /Rebalances/.test(t.textContent!) && /Expected/.test(t.textContent!))!
    expect(table.textContent).toMatch(/%/)
    expect(table.textContent).not.toMatch(/\$/)
  }, 15_000)
  it('hedges on the made-up day too', async () => {
    await open('options')
    fireEvent.click(await screen.findByRole('radio', { name: 'From the made-up day' }))
    const asked = () => calls.filter((c) => c.path === '/api/hedge').at(-1)?.body
    await waitFor(() => expect(asked()).toMatchObject({ source: 'tape' }), { timeout: 5000 })
    await act(() => new Promise((f) => setTimeout(f, 300)))
    expect(screen.queryByRole('alert')?.textContent).toBeUndefined()
    expect(asked()).toMatchObject({ day: '2026-01-05', symbol: 'ACME' })
  }, 15_000)
  it('lets a condition be typed digit by digit', async () => {
    await open('database')
    fireEvent.click(await screen.findByRole('button', { name: 'A condition' }))
    const box = screen.getByRole('spinbutton', { name: 'Value' }) as HTMLInputElement
    for (const typed of ['0', '0.0', '0.05']) {
      fireEvent.change(box, { target: { value: typed } })
      expect(box.value).toBe(typed)
    }
  }, 15_000)
  it('never mixes delays of an old setting into the new picture', async () => {
    await open('backtest')
    await waitFor(() => expect(screen.getByRole('button', { name: 'Run the day' })).toHaveProperty('disabled', false))
    const real = fetch
    vi.stubGlobal('fetch', vi.fn(async (url: string, o: RequestInit) => { await new Promise((f) => setTimeout(f, 60)); return real(url, o) }))
    fireEvent.click(screen.getByRole('button', { name: 'Compare five delays' }))
    await waitFor(() => expect(screen.getByText('100 µs', { selector: 'dt' })).toBeTruthy())
    fireEvent.click(screen.getAllByRole('radio', { name: 'Strict' })[0])
    await act(() => new Promise((f) => setTimeout(f, 500)))
    expect(screen.queryByText('50 ms', { selector: 'dt' })).toBeNull()
    expect(screen.getByRole('button', { name: 'Compare five delays' })).toHaveProperty('disabled', false)
  }, 15_000)
  it('names both ends of the time range for screen readers', async () => {
    await open('database')
    expect(screen.getByRole('slider', { name: 'From' }).getAttribute('aria-valuetext')).toBe('10:30')
    expect(screen.getByRole('slider', { name: 'Until' }).getAttribute('aria-valuetext')).toBe('11:45')
  })
  it('follows one message through the system', async () => {
    await open('')
    fireEvent.click(screen.getByRole('button', { name: 'Follow one message' }))
    expect(screen.getByText('Stop 1 of 8')).toBeTruthy()
    fireEvent.click(screen.getByRole('radio', { name: "Engineer's view" }))
    expect(screen.getByText(/36 bytes: 41 00 07/)).toBeTruthy()
    for (let i = 0; i < 7; i++) fireEvent.click(screen.getByRole('button', { name: 'Next stop' }))
    expect(screen.getByText('Stop 8 of 8')).toBeTruthy()
  })
  it('sends the plan that the menus show', async () => {
    await open('database')
    await screen.findByRole('button', { name: 'Run' })
    await waitFor(() => expect(calls.some((c) => c.path === '/api/query')).toBe(true), { timeout: 5000 })
    fireEvent.change(screen.getByLabelText('Read'), { target: { value: 'trades' } })
    fireEvent.change(screen.getByLabelText('What to work out'), { target: { value: 'sum' } })
    fireEvent.click(screen.getByRole('button', { name: 'Run' }))
    const last = () => calls.filter((c) => c.path === '/api/query').at(-1)!.body
    await waitFor(() => expect(last()).toMatchObject({ table: 'trades', group_by: ['bucket:1m'], select: [{ fn: 'sum', col: 'qty', as: 'sum_qty' }] }))
  }, 15_000)
  it('runs a backtest with the settings, and always shows the warning', async () => {
    await open('backtest')
    await waitFor(() => expect(screen.getByRole('button', { name: 'Run the day' })).toHaveProperty('disabled', false))
    fireEvent.click(screen.getAllByRole('radio', { name: 'Strict' })[0])
    fireEvent.click(screen.getByRole('button', { name: 'Run the day' }))
    expect(await screen.findByText('Profit after costs')).toBeTruthy()
    expect(screen.getByText(/Not a promise and not advice/)).toBeTruthy()
    expect(calls.at(-1)).toMatchObject({ path: '/api/backtest', body: { fill_rule: 'strict', latency_us: 100, fee_per_share: 0.001 } })
  })
  it('shows a refusal of the engine in plain words', async () => {
    await open('database')
    await waitFor(() => expect(screen.getAllByText('Live answer').length).toBe(2), { timeout: 5000 }) // everything on the page is there
    vi.stubGlobal('fetch', vi.fn(async () => new Response(JSON.stringify({ error: { code: 'unknown_column', message: 'There is no such column.', choices: ['bid', 'ask'] } }), { status: 400, headers: { 'content-type': 'application/json' } })))
    fireEvent.click(await screen.findByRole('button', { name: 'Shares per minute' }))
    expect((await screen.findByRole('alert')).textContent).toContain('There is no such column. It knows: bid, ask.')
  }, 15_000)
  it('explains a word when it is clicked', async () => {
    await open('backtest')
    fireEvent.click(screen.getByRole('button', { name: 'queue rule' }))
    expect(await screen.findByText(/whoever came first trades first/i, { selector: '[data-slot=popover-content] p' })).toBeTruthy()
  })
})

describe('scores', () => {
  it('has something to say when nothing is measured yet', async () => {
    const { Scores } = await import('../../src/pages/ScoresPage')
    render(<Scores all={[]} charts={[]} />)
    expect(screen.getByRole('heading', { name: 'Being measured' })).toBeTruthy()
    expect(screen.queryByRole('table')).toBeNull()
  })
  it('shows misses, filters them and explains each row', async () => {
    const { Scores } = await import('../../src/pages/ScoresPage')
    const { container } = render(<Scores all={fakeResults} charts={fakeCurves} />)
    expect(screen.getAllByText('Missed').length).toBeGreaterThan(2)
    fireEvent.click(screen.getByRole('radio', { name: 'Missed' }))
    expect(screen.queryByText('Fake: highest price of a day')).toBeNull()
    fireEvent.click(within(screen.getAllByRole('table', { name: 'Results' }).at(-1)!).getByRole('button', { name: /DeepLOB/ }))
    const drawer = screen.getByRole('dialog', { name: 'How it was measured' })
    for (const text of ['Why it missed', 'Fake machine for tests', 'fake123', 'fake settings, seed 1', '71.1', '66.2 ± 1.4']) expect(within(drawer).getByText(text), text).toBeTruthy()
    expect(within(drawer).getByRole('link').getAttribute('href')).toBe('https://example.com/paper')
    const { violations } = await axe.run(container, { rules: { 'color-contrast': { enabled: false } } })
    expect(violations.map((v) => `${v.id}: ${v.nodes[0].html}`)).toEqual([])
  }, 15_000)
})
