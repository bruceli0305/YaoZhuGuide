// Actual DLL/WebView2 acceptance. Catalog metadata first uses real native
// WinHTTP, then controlled catalog/account/official-page fixtures isolate races.
import assert from 'node:assert/strict'
import { chromium } from '@playwright/test'
import { mkdir, writeFile } from 'node:fs/promises'
import { resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { execFile } from 'node:child_process'
import { promisify } from 'node:util'

const profile = process.argv[process.argv.indexOf('--profile') + 1]
if (!process.argv.includes('--profile') || !profile) throw new Error('Supply an isolated logged-in Chromium --profile')
const output = resolve(process.env.YAOZHU_TEST_OUTPUT || '.local/nexus-addon-embedded-check')
await mkdir(output, { recursive: true })
const evidence = { environment: 'Actual DLL, WinHTTP, embedded UI and WebView2; controlled source/login fixtures use live eligible sample tracks', checks: [], checkedAt: new Date().toISOString() }
const bvid = 'BV1mVee6cEgo', slug = 'bilibili-bv1mvee6cego', category = 'bilibili-1846648930-c-1501296'
const otherCategory = 'bilibili-1846648930-c-1501297'
const otherBvid = 'BV1aaaaaaaaa', otherSlug = 'bilibili-bv1aaaaaaaaa'
const origin = 'https://yaozhu-player.invalid'
const watch = `https://www.bilibili.com/video/${bvid}/?p=1`
const otherWatch = `https://www.bilibili.com/video/${otherBvid}/?p=1`
const nativeCommand = async action => (await promisify(execFile)('powershell.exe', ['-NoProfile', '-NonInteractive', '-File', fileURLToPath(new URL('window-command.ps1', import.meta.url)), '-Action', action], { timeout: 25000 })).stdout.trim()
async function selectCategoryVideo(page, slug) {
  await page.locator('#category-videos').click()
  await page.locator(`#category-video-options [data-slug="${slug}"]`).click()
}
async function detailFits(page) {
  const size = await page.evaluate(() => {
    const content = document.querySelector('.content'), detail = document.querySelector('#detail'), screen = document.querySelector('.screen'), controls = document.querySelector('.player-controls')
    return { width: innerWidth, height: innerHeight, content: content.scrollHeight - content.clientHeight, detail: detail.scrollHeight - detail.clientHeight, pageX: document.documentElement.scrollWidth - innerWidth, pageY: document.documentElement.scrollHeight - innerHeight, videoHeight: screen.getBoundingClientRect().height, controlsBottom: controls.getBoundingClientRect().bottom }
  })
  assert.ok(size.content <= 1 && size.detail <= 1 && size.pageX <= 1 && size.pageY <= 1 && size.controlsBottom <= size.height + 1 && size.videoHeight >= 70, JSON.stringify(size))
  return size
}
let browser
try {
  browser = await chromium.connectOverCDP(process.env.YAOZHU_TEST_CDP_URL || 'http://127.0.0.1:9225')
  const context = browser.contexts()[0]
  evidence.mediaHttp = []
  context.on('response', response => {
    if (response.url().startsWith(`${origin}/media/`)) evidence.mediaHttp.push({ path: new URL(response.url()).pathname, status: response.status(), range: response.request().headers().range })
  })
  let page
  for (let attempt = 0; attempt < 100 && !page; ++attempt) {
    page = context.pages().find(page => page.url().startsWith(origin))
    if (!page) await new Promise(resolve => setTimeout(resolve, 100))
  }
  assert.ok(page)
  const mainNavigations = []
  page.on('framenavigated', frame => { if (frame === page.mainFrame()) mainNavigations.push(frame.url()) })
  await page.goto(origin)
  await page.waitForFunction(() => window.yaozhuLibrary?.snapshot().categories > 0, null, { timeout: 25000 })
  await page.emulateMedia({ colorScheme: 'dark' })
  assert.equal(await page.locator('html').getAttribute('data-theme'), 'light')
  const lightBackground = await page.evaluate(() => getComputedStyle(document.documentElement).backgroundColor)
  await page.locator('#theme-toggle').click()
  assert.equal(await page.locator('html').getAttribute('data-theme'), 'dark')
  assert.notEqual(await page.evaluate(() => getComputedStyle(document.documentElement).backgroundColor), lightBackground)
  await page.reload()
  await page.waitForFunction(() => window.yaozhuLibrary?.snapshot().categories > 0)
  assert.equal(await page.locator('html').getAttribute('data-theme'), 'dark')
  await page.locator('#theme-toggle').click()
  await page.reload()
  await page.waitForFunction(() => window.yaozhuLibrary?.snapshot().categories > 0)
  assert.equal(await page.locator('html').getAttribute('data-theme'), 'light')
  evidence.checks.push('light is the default even with dark system preference; theme toggle changes colors and survives reload in both modes')
  evidence.liveCategories = await page.evaluate(() => window.yaozhuLibrary.snapshot().categories)
  await page.screenshot({ path: resolve(output, 'home.png') })
  await page.locator('.collection-card').first().click()
  await page.locator('.video-row').first().waitFor({ timeout: 20000 })
  evidence.liveVideos = await page.locator('.video-row').count()
  await page.screenshot({ path: resolve(output, 'list.png') })
  await page.locator('.video-row').first().click()
  await page.locator('#play-video').waitFor({ timeout: 20000 })
  await page.screenshot({ path: resolve(output, 'detail.png') })
  evidence.checks.push('real catalog, category list and video detail load through native JSON adapter without remote HTML')
  assert.equal(await page.locator('#back-list').count(), 0)
  assert.equal(await page.locator('#detail-player-slot #player').count(), 1)
  assert.ok((await page.locator('#original-video').getAttribute('href')).startsWith('https://www.bilibili.com/video/BV'))
  assert.equal(await page.locator('#back-catalog').count(), 0)
  assert.equal(await page.locator('#category-video-options [role=option]').count(), evidence.liveVideos)
  assert.equal(await page.locator('#category-videos').getAttribute('data-slug'), await page.evaluate(() => window.yaozhuLibrary.snapshot().slug))
  evidence.checks.push('detail dropdown contains every video in the real selected category and selects the current video')
  await page.locator('#category-videos').click()
  await page.locator('#category-video-menu').waitFor()
  const menuBounds = await page.locator('#category-video-menu').boundingBox(), triggerBounds = await page.locator('#category-videos').boundingBox()
  assert.ok(menuBounds.height <= 360 && menuBounds.y >= 0 && menuBounds.y + menuBounds.height <= triggerBounds.y)
  assert.equal(await page.locator('#category-video-options [aria-selected=true]').count(), 1)
  await page.screenshot({ path: resolve(output, 'video-menu-light.png') })
  await page.locator('#category-video-search').fill('no-such-video-371991')
  assert.equal(await page.locator('#category-video-options [role=option]').count(), 0)
  assert.equal(await page.locator('#video-picker-empty').isVisible(), true)
  await page.locator('#category-video-search').fill('')
  assert.equal(await page.locator('#category-video-options [role=option]').count(), evidence.liveVideos)
  await page.locator('#category-video-search').press('Escape')
  assert.equal(await page.locator('#category-video-menu').isVisible(), false)
  assert.equal(await page.locator('#category-videos').evaluate(node => node === document.activeElement), true)
  await page.locator('#theme-toggle').click()
  await page.locator('#category-videos').press('ArrowDown')
  assert.equal(await page.locator('#category-video-options [aria-selected=true]').evaluate(node => node === document.activeElement), true)
  await page.screenshot({ path: resolve(output, 'video-menu-dark.png') })
  await page.locator('#category-video-options [aria-selected=true]').press('Escape')
  await page.locator('#theme-toggle').click()
  evidence.checks.push('owned video menu opens upward, searches all category videos, marks current entry, supports keyboard and adapts to both themes')

  assert.equal(await page.locator('#toggle').count(), 0)
  assert.equal(await page.locator('.screen #quality').count(), 1)
  evidence.detailSizes = [await detailFits(page)]
  const initialSize = await page.evaluate(() => ({ width: innerWidth, height: innerHeight }))
  for (const size of [{ width: 480, height: 600 }, { width: 986, height: 400 }, { width: 480, height: 320 }]) {
    await page.setViewportSize(size)
    evidence.detailSizes.push(await detailFits(page))
  }
  await page.setViewportSize(initialSize)
  assert.equal(await page.locator('#show-info').count(), 0)
  assert.equal(await page.locator('#video-info').count(), 0)
  assert.equal(await page.locator('#status').textContent(), '准备就绪')
  await detailFits(page)
  evidence.checks.push('detail fits default, narrow and short windows without scrolling; redundant information and outside play controls are removed')
  await page.locator('.category[aria-current=true]').click()
  await page.locator('#video-search').fill('no-such-video-739281')
  assert.equal(await page.locator('.video-row').count(), 0)
  await page.locator('#video-search').fill('')
  assert.equal(await page.locator('.video-row').count(), evidence.liveVideos)
  evidence.checks.push('in-app list search and detail return retain the selected collection')
  const fullSize = await page.evaluate(() => ({ width: innerWidth, height: innerHeight }))
  await page.setViewportSize({ width: 480, height: 600 })
  assert.equal(await page.locator('#mobile-categories').isVisible(), true)
  assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), true)
  await page.screenshot({ path: resolve(output, 'narrow.png') })
  await page.setViewportSize(fullSize)
  evidence.checks.push('480px embedded layout exposes collection selector without page overflow')

  const login = await chromium.launchPersistentContext(resolve(profile), { headless: true })
  let playback, info
  try {
    const official = await login.newPage()
    const response = official.waitForResponse(response => response.url().startsWith('https://api.bilibili.com/x/player/wbi/playurl?'), { timeout: 15000 }).then(response => response.json())
    void response.catch(() => {})
    await official.goto(watch, { waitUntil: 'domcontentloaded' })
    playback = await Promise.any([response, official.waitForFunction(() => Boolean(window.__playinfo__?.data?.dash), null, { timeout: 12000 }).then(() => official.evaluate(() => window.__playinfo__))])
    info = await official.evaluate(() => { const v = window.__INITIAL_STATE__.videoData; return { bvid: v.bvid, title: v.title, owner: { mid: v.owner.mid } } })
    assert.equal(String(info.owner.mid), '1846648930')
    assert.ok(playback.data.dash.video.some(track => track.id === 80))
  } finally { await login.close() }
  let loggedIn = false, wrongAuthor = false, slowSource = false, slowCategory = false
  let releaseSource, releaseCategory
  const metadata = { category, slug, title: info.title, description: '已登记样本的本机交互验证。', bilibili: { bvid, creatorName: '激战2的小夭竺', publicationTime: '2026-09-22', parts: [{ partNo: 1, partTitle: info.title }] } }
  const alternate = { ...metadata, slug: otherSlug, title: '本分类切换验证', bilibili: { ...metadata.bilibili, bvid: otherBvid } }
  const categories = [{ category, title: '高清播放验证', count: 2 }, { category: otherCategory, title: '空选集验证', count: 0 }]
  await context.route(`${origin}/catalog**`, async route => {
    const path = new URL(route.request().url()).pathname
    if (slowCategory && path === `/catalog/${category}`) await new Promise(resolve => { releaseCategory = resolve })
    const data = path === '/catalog' ? { categories, entries: [] } : path.endsWith(`/${slug}`) ? metadata : path.endsWith(`/${otherSlug}`) ? alternate
      : { categories, entries: path.endsWith(otherCategory) ? [] : [metadata, alternate].map(item => ({ category, slug: item.slug, title: item.title, description: '', publishedAt: '2026-09-22' })) }
    await route.fulfill({ contentType: 'application/json', body: JSON.stringify(data) }).catch(() => {})
  })
  await context.route('https://api.bilibili.com/x/web-interface/nav', route => route.fulfill({ contentType: 'application/json', body: JSON.stringify({ code: loggedIn ? 0 : -101, data: { isLogin: loggedIn, uname: loggedIn ? '测试昵称123' : '' } }) }))
  await context.route(url => url.href === watch || url.href === otherWatch, async route => {
    if (slowSource) await new Promise(resolve => { releaseSource = resolve })
    const v = { ...info, bvid: route.request().url() === otherWatch ? otherBvid : bvid, owner: wrongAuthor ? { mid: 1 } : info.owner }
    const script = `window.__INITIAL_STATE__=${JSON.stringify({ videoData: v })};window.__playinfo__=${JSON.stringify(playback)};`
    await route.fulfill({ contentType: 'text/html', body: `<!doctype html><meta charset="utf-8"><script>${script.replace(/</g, '\\u003c')}</script>` }).catch(() => {})
  })
  await page.goto(origin)
  await page.locator(`[data-collection="${category}"]`).click()
  await page.locator(`.video-row[data-slug="${slug}"]`).click()
  await page.locator('#play-video').waitFor()
  const waitReady = () => page.waitForFunction(() => window.yaozhuPlayer.snapshot().phase === 'ready', null, { timeout: 30000 })
  const snapshot = () => page.evaluate(() => window.yaozhuPlayer.snapshot())
  const openSample = async () => { await page.locator(`.video-row[data-slug="${slug}"]`).click(); await page.locator('#play-video').waitFor() }
  await page.locator('#play-video').click()
  await waitReady()
  assert.equal((await snapshot()).width, 1920)
  assert.equal(await page.locator('#player').isVisible(), true)
  assert.equal(await page.locator('aside').isVisible(), true)
  assert.equal(await page.locator('#detail-title').textContent(), info.title)
  const originalMessage = await page.evaluate(() => {
    const messages = []
    const original = window.chrome.webview.postMessage
    window.chrome.webview.postMessage = message => messages.push(message)
    try { document.querySelector('#original-video').click() }
    finally { window.chrome.webview.postMessage = original }
    return messages
  })
  assert.deepEqual(originalMessage, [`open-original:${bvid}`])
  evidence.checks.push('player remains inside detail with collection sidebar; original-video link emits a validated external-browser request')
  assert.equal(mainNavigations.some(url => url.startsWith('https://www.bilibili.com/')), false)
  evidence.checks.push('selecting a video prepares 1080P in a hidden source view; main view stays embedded')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().videoTime > 2 && !window.yaozhuPlayer.snapshot().audioPaused)
  evidence.checks.push('one Play Video click starts both tracks after preparation without a second play click')
  await page.evaluate(async () => { const video = document.querySelector('#video'); video.pause(); await video.play() })
  await page.waitForTimeout(300)
  assert.equal((await snapshot()).wanted, true)
  assert.equal((await snapshot()).audioPaused, false)
  evidence.checks.push('a queued pause from buffering cannot cancel playback already resumed by a newer play request')

  await page.evaluate(() => { window.__mediaErrors = []; for (const media of document.querySelectorAll('video,audio')) media.addEventListener('error', () => { if (media.error) window.__mediaErrors.push({ track: media.tagName, code: media.error.code }) }, true) })
  let injected = false
  const transientRange = async route => {
    if (!injected && !route.request().url().includes('/audio')) { injected = true; await new Promise(resolve => setTimeout(resolve, 6500)); await route.fulfill({ status: 503, body: '', headers: { 'Cache-Control': 'no-store' } }) }
    else await route.continue()
  }
  await context.route(`${origin}/media/**`, transientRange)
  await page.evaluate(() => { document.querySelector('#video').currentTime = 31 })
  await page.locator('#player-loading').waitFor()
  await page.waitForFunction(() => document.querySelector('#loading-hint').textContent.includes('已等待 6 秒'), null, { timeout: 12000 })
  await page.screenshot({ path: resolve(output, 'loading-seek.png') })
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().recoveries === 1 && window.yaozhuPlayer.snapshot().phase === 'ready' && !window.yaozhuPlayer.snapshot().audioPaused, null, { timeout: 30000 })
  await context.unroute(`${origin}/media/**`, transientRange)
  assert.ok(injected)
  evidence.mediaErrors = await page.evaluate(() => window.__mediaErrors)
  assert.ok(evidence.mediaErrors.some(error => error.code === 2))
  evidence.checks.push('a temporary range failure during seek reloads both tracks once at the latest position instead of entering a permanent error')
  assert.equal(await page.locator('#player-loading').isVisible(), false)
  evidence.checks.push('an unbuffered seek still recovers after a read fails beyond five seconds; central spinner reports elapsed wait and clears on playback')
  injected = false
  await context.route(`${origin}/media/**`, transientRange)
  await page.evaluate(() => { document.querySelector('#video').currentTime = 14 })
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().recoveries === 2 && window.yaozhuPlayer.snapshot().phase === 'ready' && !window.yaozhuPlayer.snapshot().audioPaused, null, { timeout: 30000 })
  await context.unroute(`${origin}/media/**`, transientRange)
  assert.ok(injected)
  assert.equal(await page.locator('#player-loading').isVisible(), false)
  evidence.checks.push('seeking back after playback gets its own bounded recovery and preserves both tracks and playback intent')

  await page.evaluate(async () => {
    const video = document.querySelector('#video'), targets = [3, 29, 6, 32, 9, 34, 12, 27]
    for (let i = 0; i < 80; i++) { video.currentTime = targets[i % targets.length]; await new Promise(resolve => setTimeout(resolve, 22)) }
    video.currentTime = 12
  })
  await page.waitForFunction(() => { const s = window.yaozhuPlayer.snapshot(); return s.phase === 'ready' && !s.seeking && !s.buffering && !s.videoPaused && !s.audioPaused && s.videoTime >= 12 && Math.abs(s.videoTime - s.audioTime) < .2 }, null, { timeout: 30000 })
  evidence.rapidSeek = await snapshot()
  assert.ok(evidence.rapidSeek.videoTime < 18)
  evidence.checks.push('80 rapid seeks settle at the last target and resume synchronized playback')
  const videoBounds = await page.locator('#video').boundingBox()
  const timelineY = videoBounds.y + videoBounds.height - 22
  await page.mouse.move(videoBounds.x + 24, timelineY)
  await page.waitForTimeout(150)
  await page.mouse.down()
  for (const ratio of [.15,.8,.25,.75,.35,.7,.2,.85,.4,.65,.3]) {
    await page.mouse.move(videoBounds.x + 18 + (videoBounds.width - 36) * ratio, timelineY)
    await page.waitForTimeout(24)
  }
  await page.mouse.up()
  await page.waitForFunction(() => { const s = window.yaozhuPlayer.snapshot(); return s.phase === 'ready' && !s.seeking && !s.buffering && !s.videoPaused && !s.audioPaused && Math.abs(s.videoTime - s.audioTime) < .2 }, null, { timeout: 30000 })
  evidence.mouseScrub = await snapshot()
  evidence.checks.push('rapid mouse dragging across the native video timeline resumes both tracks without a playback error')

  const invalidEpoch = await page.evaluate(async () => {
    const url = new URL(document.querySelector('#video').src)
    const statuses = []
    for (const epoch of ['-1', 'bad', '1000000001', '0']) { url.searchParams.set('epoch', epoch); statuses.push((await fetch(url, { headers: { Range: 'bytes=0-1023' } })).status) }
    return statuses
  })
  assert.deepEqual(invalidEpoch, [404, 404, 404, 404])
  await page.locator('#video').press('Space')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().videoPaused && window.yaozhuPlayer.snapshot().audioPaused)
  await page.evaluate(async () => { const video = document.querySelector('#video'); for (const time of [5, 25, 8, 29, 16]) { video.currentTime = time; await new Promise(resolve => setTimeout(resolve, 25)) } })
  await page.waitForFunction(() => { const s = window.yaozhuPlayer.snapshot(); return !s.seeking && s.videoPaused && s.audioPaused && Math.abs(s.videoTime - 16) < .2 && Math.abs(s.videoTime - s.audioTime) < .2 })
  await page.locator('#video').press('Space')
  await page.waitForFunction(() => !window.yaozhuPlayer.snapshot().videoPaused && !window.yaozhuPlayer.snapshot().audioPaused)
  evidence.checks.push('rapid seek preserves a paused state; invalid media epochs cannot reset or access playback')
  const samples = []
  for (let i = 0; i < 40; i++) { await page.waitForTimeout(100); samples.push(await snapshot()) }
  const stable = samples.filter(s => !s.buffering && !s.seeking && !s.videoPaused && !s.audioPaused)
  assert.ok(stable.length >= 25)
  evidence.maxDriftMs = Math.round(Math.max(...stable.map(s => Math.abs(s.videoTime - s.audioTime))) * 1000)
  assert.ok(evidence.maxDriftMs < 200)
  evidence.checks.push('actual native ranges decode 1080P video and audio with short-sample drift below 200ms')
  await page.evaluate(() => { document.querySelector('#video').currentTime = 12 })
  await page.waitForFunction(() => { const s = window.yaozhuPlayer.snapshot(); return s.videoTime >= 12 && !s.audioPaused && Math.abs(s.videoTime - s.audioTime) < .2 })
  await page.locator('#quality').selectOption('64')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().width === 1280 && !window.yaozhuPlayer.snapshot().audioPaused)
  await page.locator('#quality').selectOption('80')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().width === 1920 && !window.yaozhuPlayer.snapshot().audioPaused)
  await page.screenshot({ path: resolve(output, 'player.png') })
  evidence.checks.push('seek and 720P/1080P switching resume both tracks')
  await page.locator('#video').press('Space')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().videoPaused && window.yaozhuPlayer.snapshot().audioPaused)
  await page.locator('#video').press('Space')
  await page.waitForFunction(() => !window.yaozhuPlayer.snapshot().videoPaused && !window.yaozhuPlayer.snapshot().audioPaused)
  await page.locator('#fullscreen-video').click()
  await page.waitForFunction(() => document.fullscreenElement?.classList.contains('screen'))
  assert.equal(await page.locator('#quality').isVisible(), true)
  await page.locator('#quality').selectOption('64')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().width === 1280 && !window.yaozhuPlayer.snapshot().audioPaused)
  assert.equal(await page.evaluate(() => document.fullscreenElement?.classList.contains('screen')), true)
  await page.screenshot({ path: resolve(output, 'fullscreen.png') })
  await page.locator('#fullscreen-video').click()
  await page.waitForFunction(() => !document.fullscreenElement)
  await page.locator('#quality').selectOption('80')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().width === 1920 && !window.yaozhuPlayer.snapshot().audioPaused)
  await detailFits(page)
  evidence.checks.push('native in-video play/pause controls both tracks; quality remains usable inside the fullscreen player')

  const playingSource = await page.locator('#video').getAttribute('src')
  await page.locator('#theme-toggle').click()
  assert.equal(await page.locator('html').getAttribute('data-theme'), 'dark')
  await page.waitForFunction(() => !window.yaozhuPlayer.snapshot().audioPaused && !window.yaozhuPlayer.snapshot().videoPaused)
  assert.equal(await page.locator('#video').getAttribute('src'), playingSource)
  await page.screenshot({ path: resolve(output, 'player-dark.png') })
  await page.setViewportSize({ width: 480, height: 600 })
  await detailFits(page)
  await page.screenshot({ path: resolve(output, 'player-dark-narrow.png') })
  await page.locator('#theme-toggle').click()
  await page.screenshot({ path: resolve(output, 'player-light-narrow.png') })
  await page.locator('#category-videos').click()
  const narrowMenu = await page.locator('#category-video-menu').boundingBox()
  assert.ok(narrowMenu.x >= 0 && narrowMenu.x + narrowMenu.width <= 480 && narrowMenu.y >= 0)
  await detailFits(page)
  await page.screenshot({ path: resolve(output, 'video-menu-narrow.png') })
  await page.locator('#close-video-picker').click()

  await page.setViewportSize(fullSize)
  evidence.checks.push('theme switching preserves the active media source and playback; both themes fit at 480px')
  await page.locator('#category-videos').click()
  await page.locator('#category-video-search').fill('本分类切换验证')
  await page.locator('#category-video-search').press('Enter')
  await page.waitForFunction(slug => window.yaozhuLibrary.snapshot().slug === slug && window.yaozhuPlayer.snapshot().phase === 'ready', otherSlug)
  assert.equal(await page.locator('#detail-title').textContent(), alternate.title)
  assert.equal(await page.locator('#category-videos').evaluate(node => node === document.activeElement), true)
  assert.equal(await page.locator('#original-video').getAttribute('href'), `https://www.bilibili.com/video/${otherBvid}/`)
  await page.waitForFunction(() => !window.yaozhuPlayer.snapshot().audioPaused && !window.yaozhuPlayer.snapshot().videoPaused)
  await selectCategoryVideo(page, slug)
  await page.waitForFunction(slug => window.yaozhuLibrary.snapshot().slug === slug && window.yaozhuPlayer.snapshot().phase === 'ready', slug)
  assert.equal(await page.locator('aside').isVisible(), true)
  evidence.checks.push('category dropdown switches detail, original URL and playback in place, then switches back using controlled source fixtures')
  await page.locator('.category[aria-current=true]').click()
  await page.locator('.video-row').first().waitFor()
  await page.waitForTimeout(1000)
  assert.equal(await page.locator('#player').isVisible(), false)
  assert.equal((await snapshot()).videoPaused, true)
  assert.equal((await snapshot()).audioPaused, true)
  assert.equal(new URL(page.url()).origin, origin)
  evidence.checks.push('return to collection remains embedded without iframe re-entry or continued media')
  wrongAuthor = true
  await openSample()
  await page.locator('#play-video').click()
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().phase === 'error')
  await page.locator('.category[aria-current=true]').click()
  wrongAuthor = false
  slowSource = true
  await openSample()
  await page.locator('#play-video').click()
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().phase === 'loading')
  await page.locator('.category[aria-current=true]').click()
  releaseSource?.(); slowSource = false
  await page.waitForTimeout(500)
  assert.equal(await page.locator('.video-row').first().isVisible(), true)
  evidence.checks.push('wrong author and slow-source cancellation return immediately without trapping the window')
  await openSample()
  await page.locator('#play-video').click()
  await waitReady()
  await page.locator('#theme-toggle').click()
  await page.locator('#login-video').click()
  await page.waitForURL('https://passport.bilibili.com/**', { timeout: 15000, waitUntil: 'domcontentloaded' })
  await page.locator('.yaozhu-login-modes').waitFor({ state: 'attached' })
  assert.equal(await page.locator('#biliMainFooter').isVisible(), false)
  await page.mouse.wheel(0, 1200)
  assert.equal(await page.evaluate(() => scrollY), 0)
  await page.evaluate(() => { location.href = 'https://www.bilibili.com/' })
  await page.waitForTimeout(150)
  assert.equal(new URL(page.url()).hostname, 'passport.bilibili.com')
  const popup = page.waitForEvent('popup', { timeout: 500 }).then(() => true, () => false)
  await page.evaluate(() => window.open('https://www.bilibili.com/'))
  assert.equal(await popup, false)
  evidence.checks.push('official login fits without scrolling; main-window and popup escape navigation are blocked')
  loggedIn = true
  await page.waitForURL(`${origin}/**`, { timeout: 18000, waitUntil: 'domcontentloaded' })
  await waitReady()
  await page.locator('#detail-title').filter({ hasText: info.title }).waitFor({ state: 'attached' })
  assert.equal(await page.locator('#player').isVisible(), true)
  assert.equal(await page.locator('html').getAttribute('data-theme'), 'dark')
  assert.equal(await page.locator('#login-label').textContent(), '测试昵称123')
  assert.equal(await page.locator('#login-video').isDisabled(), true)
  evidence.checks.push('confirmed login fixture automatically returns to embedded detail and prepares selected video with nickname')
  await page.locator('.category[aria-current=true]').click()
  await page.locator('.video-row').first().waitFor()
  slowCategory = true
  await page.reload()
  await page.locator(`[data-category="${otherCategory}"]`).click()
  releaseCategory?.(); slowCategory = false
  await page.waitForTimeout(500)
  assert.equal(await page.locator('#heading').textContent(), '空选集验证')
  evidence.checks.push('late category results cannot replace a newer selected collection')
  assert.equal(mainNavigations.some(url => url.startsWith('https://v2.gw2.org.cn/')), false)
  assert.equal(mainNavigations.some(url => url.startsWith('https://www.bilibili.com/video/')), false)
  evidence.checks.push('no remote website HTML or official video page is loaded in the main view')
  await page.locator(`[data-category="${category}"]`).click()
  await page.locator(`.video-row[data-slug="${slug}"]`).click()
  await page.locator('#play-video').click(); await waitReady()
  await page.waitForFunction(() => !window.yaozhuPlayer.snapshot().videoPaused && !window.yaozhuPlayer.snapshot().audioPaused)
  const closed = page.waitForEvent('close', { timeout: 20000 })
  await page.locator('.window-close').click()
  await closed
  evidence.close = { closed: true, via: 'owned page close button' }
  evidence.passed = true
} catch (error) {
  evidence.passed = false
  evidence.failure = error.message.replace(/https?:\/\/[^\s)"']+/g, '[URL omitted]')
  process.exitCode = 1
} finally {
  if (browser) await browser.close()
  await writeFile(resolve(output, 'result.json'), JSON.stringify(evidence, null, 2))
  console.log(JSON.stringify(evidence, null, 2))
}
