import AxeBuilder from '@axe-core/playwright'
import { expect, test, type Page } from '@playwright/test'

const pages = ['', 'database', 'backtest', 'options', 'ai', 'scores', 'about']

// Collects everything that goes wrong in the console, also what the security
// policy blocks.
function listen(page: Page) {
  const errors: string[] = []
  page.on('console', (m) => { if (m.type() === 'error') errors.push(m.text()) })
  page.on('pageerror', (e) => errors.push(e.message))
  return errors
}
async function open(page: Page, id: string, theme = 'light') {
  await page.addInitScript((t) => { localStorage.setItem('guide', 'seen'); localStorage.setItem('theme', t) }, theme)
  await page.goto(`/#/${id}`)
  await expect(page.getByRole('heading', { level: 1 })).toBeVisible()
  await expect(page.getByText('Waiting for the server')).toHaveCount(0, { timeout: 45_000 })
}

for (const id of pages) {
  test(`${id || 'home'} fits the screen and has no errors`, async ({ page }) => {
    const errors = listen(page)
    await open(page, id)
    const wide = await page.evaluate(() => {
      const limit = document.documentElement.clientWidth
      const scrolls = (el: Element | null): boolean => !!el && (/auto|scroll|hidden/.test(getComputedStyle(el).overflowX) || scrolls(el.parentElement))
      const out = [...document.querySelectorAll('main *, header *, footer *')].filter((el) => el.getBoundingClientRect().right > limit + 1 && !scrolls(el.parentElement))
      // A menu cuts a long choice without a trace: measure the words instead.
      const pen = document.createElement('canvas').getContext('2d')!
      const cut = [...document.querySelectorAll('select')].flatMap((el) => {
        const style = getComputedStyle(el)
        pen.font = `${style.fontWeight} ${style.fontSize} ${style.fontFamily}`
        const room = el.clientWidth - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight)
        return [...el.options].filter((o) => pen.measureText(o.text).width > room + 1).map((o) => o.text)
      })
      return { page: document.documentElement.scrollWidth - limit, out: out.slice(0, 3).map((el) => el.outerHTML.slice(0, 120)), cut }
    })
    expect(wide).toEqual({ page: 0, out: [], cut: [] })
    expect(errors).toEqual([])
  })
  for (const theme of ['light', 'dark'])
    test(`${id || 'home'} is accessible in ${theme}`, async ({ page }) => {
      await page.emulateMedia({ reducedMotion: 'reduce' })
      await open(page, id, theme)
      const { violations } = await new AxeBuilder({ page }).withTags(['wcag2a', 'wcag2aa', 'wcag21aa', 'wcag22aa']).analyze()
      expect(violations.map((v) => `${v.id}: ${v.nodes.map((n) => n.html.slice(0, 120)).join(' | ')}`)).toEqual([])
    })
}

test.describe('the guide', () => {
  test('opens once, walks through the pages and can be replayed', async ({ page }) => {
    const errors = listen(page)
    await page.goto('/')
    const guide = page.getByRole('dialog', { name: 'Guide' })
    await expect(guide).toBeVisible()
    await guide.getByRole('button', { name: 'Show me around' }).click()
    for (let i = 1; i <= 8; i++) {
      await expect(guide.getByText(`${i} of 8`)).toBeVisible()
      const card = page.locator('.guide-card')
      await expect.poll(async () => { const b = (await card.boundingBox())!; const v = page.viewportSize()!; return b.x >= 0 && b.y >= 0 && b.x + b.width <= v.width && b.y + b.height <= v.height }).toBe(true)
      await expect.poll(async () => (await page.locator('.guide-hole').boundingBox())!.width).toBeGreaterThan(40) // the light is on something
      if (i < 8) await page.keyboard.press('Enter') // the main button has the focus
    }
    await guide.getByRole('button', { name: 'Start' }).click()
    await expect(guide).toBeHidden()
    await page.reload()
    await expect(page.getByRole('heading', { level: 1 })).toBeVisible()
    await expect(guide).toBeHidden()
    await page.getByRole('button', { name: 'Guide' }).click()
    await expect(guide).toBeVisible()
    expect(errors).toEqual([])
  })
  test('can be left with Escape or Skip', async ({ page }) => {
    await page.goto('/')
    const guide = page.getByRole('dialog', { name: 'Guide' })
    await expect(guide).toBeVisible() // a key pressed before it opens goes nowhere
    await page.keyboard.press('Escape')
    await expect(guide).toBeHidden()
    await page.getByRole('button', { name: 'Guide' }).click()
    await guide.getByRole('button', { name: 'Show me around' }).click()
    await guide.getByRole('button', { name: 'Skip' }).click()
    await expect(guide).toBeHidden()
  })
})

test('messages travel in the diagram, and one can be followed', async ({ page }) => {
  await open(page, '')
  const packet = page.locator('#map animateMotion').first().locator('..')
  const at = async () => (await packet.boundingBox())!.x
  const before = await at()
  await expect.poll(at).not.toBe(before)
  await page.getByRole('button', { name: 'Follow one message' }).click()
  await expect(page.getByText('Stop 1 of 8')).toBeVisible()
  await page.getByRole('button', { name: 'Next stop' }).click()
  await expect(page.getByText('Stop 2 of 8')).toBeVisible()
})

test('a question gives an answer', async ({ page }) => {
  await open(page, 'database/query')
  await page.getByRole('button', { name: 'Shares per minute' }).click()
  await expect(page.getByText('Rows read')).toBeVisible({ timeout: 45_000 })
  await page.getByRole('button', { name: 'Run', exact: true }).click()
  await expect(page.getByText('Time in the engine')).toBeVisible()
})

test('a prepared question brings its answer into view', async ({ page }) => {
  await open(page, 'ai')
  await page.getByRole('button', { name: 'What did BOLT do in its first ten minutes?' }).click()
  await expect(page.getByRole('heading', { name: 'Answer', exact: true })).toBeInViewport()
  await expect(page.getByText('Rows read')).toBeVisible({ timeout: 45_000 })
})

test('a backtest runs and shows its warning', async ({ page }) => {
  await open(page, 'backtest/run')
  await page.getByRole('button', { name: 'Run the day' }).click()
  await expect(page.getByText('Profit after costs')).toBeVisible({ timeout: 45_000 })
  await expect(page.getByText('Not a promise and not advice.')).toBeVisible()
})

test('the recorded run shows a worker dying, and all jobs done', async ({ page }) => {
  await open(page, 'backtest/machines')
  await expect(page.getByRole('heading', { name: 'Share the work, and lose a machine' })).toBeInViewport()
  const run = page.locator('#machine-run')
  await run.getByRole('button', { name: 'Worker B is killed' }).click()
  await expect(run.getByText('Silent')).toBeVisible()
  await run.getByRole('button', { name: 'counts as dead' }).click()
  await expect(run.getByRole('listitem').filter({ hasText: 'Worker B' }).getByText('Counts as dead', { exact: true })).toBeVisible()
  await run.getByRole('button', { name: 'Play', exact: true }).click()
  await expect(run.getByText('144 of 144 done')).toBeVisible({ timeout: 20_000 })
  await expect(run.getByText('the result is the same to the last digit')).toBeVisible()
})

test('sliders work with the keyboard and change the price', async ({ page }) => {
  await open(page, 'options')
  const best = page.getByText('Best answer we have:')
  const before = await best.textContent()
  await page.getByRole('slider', { name: 'Strike' }).focus()
  await page.keyboard.press('PageUp')
  await expect.poll(() => best.textContent()).not.toBe(before)
})

test('terms explain themselves by mouse or tap', async ({ page, isMobile }) => {
  await open(page, 'backtest')
  const term = page.getByRole('button', { name: 'queue rule' })
  await (isMobile ? term.tap() : term.hover())
  await expect(page.getByText('Your place in the line. At the same price')).toBeVisible()
})

test('a server that never answers leads to a labelled example', async ({ page }) => {
  test.setTimeout(90_000)
  await page.route('**/api/**', (r) => r.abort())
  await page.addInitScript(() => localStorage.setItem('guide', 'seen'))
  await page.goto('/#/options')
  await expect(page.getByText(/Placeholder, not measured|Recorded example/).first()).toBeVisible({ timeout: 60_000 })
  await expect(page.getByText('Live answer')).toHaveCount(0)
})
