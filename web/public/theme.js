// Runs before the first paint, so that the page never flashes in the wrong colours.
(function () {
  var saved = null
  try { saved = localStorage.getItem('theme') } catch (e) { /* storage is switched off */ }
  var dark = saved ? saved === 'dark' : matchMedia('(prefers-color-scheme: dark)').matches
  document.documentElement.classList.toggle('dark', dark)
  document.querySelector('meta[name="theme-color"]').setAttribute('content', dark ? '#4a1035' : '#5a1440')
})()
