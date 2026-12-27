const q = new URLSearchParams(location.search), W = +(q.get('w') || 390), H = +(q.get('h') || 844)
const out = document.getElementById('o'), say = (s) => { out.textContent += s + '\n' }
const wait = (ms) => new Promise((r) => setTimeout(r, ms))
const until = async (f, what, ms = 30000) => { const t = Date.now(); for (;;) { let v; try { v = f() } catch { v = null } if (v) return v; if (Date.now() - t > ms) throw Error('never: ' + what); await wait(100) } }
const set = (guide, theme) => { guide ? localStorage.setItem('guide', guide) : localStorage.removeItem('guide'); localStorage.setItem('theme', theme) }
let n = 0
async function open(p, w = W, h = H) {
  const f = document.createElement('iframe'); f.width = w; f.height = h; f.src = `/?f=${++n}#/${p}`
  document.getElementById('f').append(f)
  await new Promise((r) => { f.onload = r })
  f.errors = []; f.contentWindow.addEventListener('error', (e) => f.errors.push(e.message))
  f.contentWindow.addEventListener('securitypolicyviolation', (e) => f.errors.push('policy ' + e.blockedURI))
  f.d = f.contentDocument
  await until(() => f.d.querySelector('h1') || f.d.querySelector('dialog[open]'), 'title of ' + p)
  await until(() => !f.d.body.textContent.includes('Waiting for the server'), 'server ' + p, 45000)
  await wait(700); return f
}
const btn = (f, name, sel = 'button,a,[role=button]') => [...f.d.querySelectorAll(sel)].find((b) => (b.getAttribute('aria-label') || b.textContent).trim().startsWith(name))
const has = (f, t) => f.d.body.textContent.includes(t)
function fits(f) {
  const d = f.d, win = f.contentWindow, limit = d.documentElement.clientWidth, cs = (e) => win.getComputedStyle(e)
  const scrolls = (e) => !!e && (/auto|scroll|hidden/.test(cs(e).overflowX) || scrolls(e.parentElement))
  const id = (e) => e.outerHTML.replace(/\s+/g, ' ').slice(0, 130)
  const wide = [...d.querySelectorAll('main *, header *, footer *')].filter((e) => e.getBoundingClientRect().right > limit + 1 && !scrolls(e.parentElement))
  const cut = [...d.querySelectorAll('main *, header *, footer *')].filter((e) => e.scrollWidth > e.clientWidth + 1 && e.clientWidth > 0 && /hidden|clip/.test(cs(e).overflowX) && !/absolute/.test(cs(e).position) && e.textContent.trim())
  const zoom = [...d.querySelectorAll('input:not([type=range]):not([type=checkbox]):not([type=radio]),select,textarea')].filter((e) => e.getClientRects().length && parseFloat(cs(e).fontSize) < 16)
  const small = [...d.querySelectorAll('button,[role=button],[role=switch],[role=combobox],select')].filter((e) => { const r = e.getBoundingClientRect(); return r.width && (r.height < 24 || r.width < 24) && cs(e).display !== 'inline' })
  const tiny = [...d.querySelectorAll('svg text')].filter((e) => { const r = e.getBoundingClientRect(); const s = e.ownerSVGElement, k = s && s.getScreenCTM() ? s.getScreenCTM().a : 1; return r.width && parseFloat(cs(e).fontSize) * k < 9 })
  const pen = document.createElement('canvas').getContext('2d')
  const menus = [...d.querySelectorAll('select')].filter((e) => e.getClientRects().length).flatMap((e) => { const c = cs(e); pen.font = `${c.fontWeight} ${c.fontSize} ${c.fontFamily}`; const room = e.clientWidth - parseFloat(c.paddingLeft) - parseFloat(c.paddingRight); return [...e.options].filter((o) => pen.measureText(o.text).width > room + 1).map((o) => `${o.text}${o.selected ? '(chosen)' : ''} ${Math.round(pen.measureText(o.text).width)}>${Math.round(room)}`) })
  return { menus, page: d.documentElement.scrollWidth - limit, wide: wide.slice(0, 4).map(id), cut: cut.slice(0, 4).map(id), zoom: zoom.length + ' ' + zoom.slice(0, 2).map(id), small: small.map((e) => (e.textContent.trim() || e.outerHTML.slice(0, 60)) + ' ' + Math.round(e.getBoundingClientRect().height)).join(', '), tinyChartText: tiny.length }
}
async function view() {
  await wait(8000)
  set(q.get('guide') ? null : 'seen', q.get('theme') || 'light')
  const k = +(q.get('n') || 4), y = +(q.get('y') || 0), p = q.get('p') || ''
  const fs = await Promise.all(Array.from({ length: k }, () => open(p)))
  await Promise.all(fs.map(async (f) => { for (const c of (q.get('click') || '').split('|').filter(Boolean)) { (await until(() => btn(f, c), c)).click(); await wait(+(q.get('pause') || 1500)) } }))
  if (!q.get('stay')) fs.forEach((f, i) => f.contentWindow.scrollTo({ top: y + i * (H - 44), behavior: 'instant' }))
  await wait(800); say(`${p} height ${fs[0].d.documentElement.scrollHeight}`)
}
async function guideSteps() { await wait(8000) // one frame for each step of the guide, stopped at that step
  set(null, q.get('theme') || 'light'); const from = +(q.get('from') || 0), k = +(q.get('n') || 4)
  for (let i = from; i < from + k; i++) {
    localStorage.removeItem('guide'); const f = await open('')
    if (i > 0) { (await until(() => btn(f, 'Show me around'), 'show')).click(); for (let s = 1; s <= i; s++) { await until(() => has(f, `${s} of 8`), 'step ' + s); await wait(900); if (s < i) f.d.querySelector('.guide-card').querySelectorAll('button').forEach((b) => /^(Next|Continue)/.test(b.textContent.trim()) && b.click()) } }
    await wait(500)
    const c = f.d.querySelector('.guide-card'); if (c) { const b = c.getBoundingClientRect(); say(`step ${i}: card ${[b.left, b.top, b.right, b.bottom].map(Math.round)} ${b.left >= 0 && b.top >= 0 && b.right <= W && b.bottom <= H ? 'inside' : 'OUTSIDE'}; buttons ${[...c.querySelectorAll('button')].map((x) => x.textContent.trim())}`) }
  }
}
async function check(name, f) { try { const r = await f(); say(`ok    ${name}${r ? ' ' + r : ''}`) } catch (e) { say(`FAIL  ${name}: ${e.message}`) } document.querySelectorAll('iframe').forEach((x) => x.remove()) }
async function fit() {
  await wait(8000)
  for (const p of (q.get('p') ?? ',database,backtest,options,ai,scores,about,database/query,backtest/run,backtest/line').split(',')) await check(`${p || 'home'} fits ${W}`, async () => { set('seen', 'light'); const f = await open(p); const r = fits(f); if (r.page || r.wide.length || r.menus.length || f.errors.length) throw Error(JSON.stringify([r, f.errors])); return JSON.stringify(r) })
  say('ALL FINISHED')
}
async function axe() {
  for (const t of ['light', 'dark']) for (const p of ['', 'database', 'backtest', 'options', 'ai', 'scores', 'about']) await check(`axe ${p || 'home'} ${t}`, async () => {
    set('seen', t); const f = await open(p); const s = f.d.createElement('script'); s.src = '/axe.min.js'; f.d.head.append(s); await new Promise((r) => { s.onload = r }); await wait(1200)
    const { violations: v } = await f.contentWindow.axe.run(f.d, { runOnly: ['wcag2a', 'wcag2aa', 'wcag21aa', 'wcag22aa'], iframes: false }); if (v.length) throw Error(v.map((x) => x.id + ': ' + x.nodes.slice(0, 3).map((m) => m.html.slice(0, 140)).join(' | ')).join('\n')) })
  say('ALL FINISHED')
}
async function flows() {
  await wait(8000)
  const go = async (p) => { set('seen', 'light'); return open(p) }
  await check('guide opens once, 8 steps inside the screen, start, stays away, can be replayed', async () => {
    set(null, 'light'); let f = await open(''); (await until(() => btn(f, 'Show me around'), 'welcome')).click()
    for (let i = 1; i <= 8; i++) { await until(() => has(f, `${i} of 8`), i + ' of 8')
      await until(() => { const b = f.d.querySelector('.guide-card').getBoundingClientRect(); return b.left >= 0 && b.top >= 0 && b.right <= W && b.bottom <= H }, 'card inside at ' + i, 8000)
      await until(() => f.d.querySelector('.guide-hole').getBoundingClientRect().width > 40, 'light at ' + i, 8000)
      await until(() => f.d.querySelector('.guide-card').contains(f.d.activeElement), 'focus at ' + i, 4000); f.d.activeElement.click() }
    await until(() => !f.d.querySelector('dialog[open]'), 'guide closed'); f = await open(''); await wait(600); if (f.d.querySelector('dialog[open]')) throw Error('opened again')
    btn(f, 'Guide').click(); await until(() => f.d.querySelector('dialog[open]'), 'replay') })
  await check('guide can be skipped', async () => { const f = await go(''); btn(f, 'Guide').click(); (await until(() => btn(f, 'Show me around'), 'w')).click(); (await until(() => btn(f, 'Skip', 'dialog button'), 'skip')).click(); await until(() => !f.d.querySelector('dialog[open]'), 'closed') })
  await check('diagram moves and one message can be followed', async () => { const f = await go(''); const m = f.d.querySelector('#map animateMotion').parentElement, x = m.getBoundingClientRect(); await until(() => { const b = m.getBoundingClientRect(); return b.x !== x.x || b.y !== x.y }, 'moving'); btn(f, 'Follow one message').click(); await until(() => has(f, 'Stop 1 of 8'), 's1'); btn(f, 'Next stop').click(); await until(() => has(f, 'Stop 2 of 8'), 's2') })
  await check('a question gives an answer', async () => { const f = await go('database/query'); btn(f, 'Shares per minute').click(); await until(() => has(f, 'Rows read'), 'rows'); btn(f, 'Run').click(); await until(() => has(f, 'Time in the engine'), 'time'); await wait(800); return JSON.stringify(fits(f)) })
  await check('a backtest runs and shows its warning', async () => { const f = await go('backtest/run'); btn(f, 'Run the day').click(); await until(() => has(f, 'Profit after costs'), 'profit', 45000); if (!has(f, 'Not a promise and not advice.')) throw Error('no warning'); await wait(800); return JSON.stringify(fits(f)) })
  await check('slider keys change the price', async () => { const f = await go('options'); const t = () => f.d.body.textContent.match(/Best answer we have:.{0,20}/)[0], a = t(); const s = [...f.d.querySelectorAll('[role=slider],input[type=range]')].find((e) => /Strike/.test(e.getAttribute('aria-label') || f.d.getElementById(e.getAttribute('aria-labelledby'))?.textContent || '')); s.focus(); s.dispatchEvent(new f.contentWindow.KeyboardEvent('keydown', { key: 'PageUp', bubbles: true })); await until(() => t() !== a, 'new price') })
  await check('a prepared question brings its answer into view', async () => { const f = await go('ai'); btn(f, 'What did BOLT do').click(); await until(() => has(f, 'Rows read'), 'rows'); await wait(500); const h = [...f.d.querySelectorAll('h3')].find((x) => x.textContent === 'Answer').getBoundingClientRect(); if (h.top < 56 || h.top > 120) throw Error('answer at ' + h.top); return Math.round(h.top) })
  await check('a tap explains a term', async () => { const f = await go('backtest'); btn(f, 'queue rule').click(); await until(() => has(f, 'Your place in the line. At the same price'), 'text') })
  say('ALL FINISHED')
}
({ fit, flows, axe, guide: guideSteps })[q.get('do')]?.() ?? view()
