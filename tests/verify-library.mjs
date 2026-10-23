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
const output = resolve('.local/nexus-addon-embedded-check')
await mkdir(output, { recursive: true })
const evidence = { environment: 'Actual DLL, WinHTTP, embedded UI and WebView2; controlled source/login fixtures use live eligible sample tracks', checks: [], checkedAt: new Date().toISOString() }
const bvid = 'BV1mVee6cEgo', slug = 'bilibili-bv1mvee6cego', category = 'bilibili-1846648930-c-1501296'
const otherCategory = 'bilibili-1846648930-c-1501297'
const origin = 'https://yaozhu-player.invalid'
const watch = `https://www.bilibili.com/video/${bvid}/?p=1`
const nativeCommand = async action => (await promisify(execFile)('powershell.exe', ['-NoProfile', '-NonInteractive', '-File', fileURLToPath(new URL('window-command.ps1', import.meta.url)), '-Action', action], { timeout: 25000 })).stdout.trim()
let browser
try {
  browser = await chromium.connectOverCDP('http://127.0.0.1:9225')
  const context = browser.contexts()[0]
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
  await page.locator('#back-list').click()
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
  const categories = [{ category, title: '高清播放验证', count: 1 }, { category: otherCategory, title: '空选集验证', count: 0 }]
  await context.route(`${origin}/catalog**`, async route => {
    const path = new URL(route.request().url()).pathname
    if (slowCategory && path === `/catalog/${category}`) await new Promise(resolve => { releaseCategory = resolve })
    const data = path === '/catalog' ? { categories, entries: [] } : path.endsWith(`/${slug}`) ? metadata
      : { categories, entries: path.endsWith(otherCategory) ? [] : [{ category, slug, title: info.title, description: '', publishedAt: '2026-09-22' }] }
    await route.fulfill({ contentType: 'application/json', body: JSON.stringify(data) }).catch(() => {})
  })
  await context.route('https://api.bilibili.com/x/web-interface/nav', route => route.fulfill({ contentType: 'application/json', body: JSON.stringify({ code: loggedIn ? 0 : -101, data: { isLogin: loggedIn, uname: loggedIn ? '测试昵称123' : '' } }) }))
  await context.route(watch, async route => {
    if (slowSource) await new Promise(resolve => { releaseSource = resolve })
    const v = wrongAuthor ? { ...info, owner: { mid: 1 } } : info
    const script = `window.__INITIAL_STATE__=${JSON.stringify({ videoData: v })};window.__playinfo__=${JSON.stringify(playback)};`
    await route.fulfill({ contentType: 'text/html', body: `<!doctype html><meta charset="utf-8"><script>${script.replace(/</g, '\\u003c')}</script>` }).catch(() => {})
  })
  await page.goto(origin)
  await page.locator(`[data-collection="${category}"]`).click()
  await page.locator(`[data-slug="${slug}"]`).click()
  await page.locator('#play-video').waitFor()
  const waitReady = () => page.waitForFunction(() => window.yaozhuPlayer.snapshot().phase === 'ready', null, { timeout: 30000 })
  const snapshot = () => page.evaluate(() => window.yaozhuPlayer.snapshot())
  await page.locator('#play-video').click()
  await waitReady()
  assert.equal((await snapshot()).width, 1920)
  assert.equal(await page.locator('#player').isVisible(), true)
  assert.equal(mainNavigations.some(url => url.startsWith('https://www.bilibili.com/')), false)
  evidence.checks.push('selecting a video prepares 1080P in a hidden source view; main view stays embedded')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().videoTime > 2 && !window.yaozhuPlayer.snapshot().audioPaused)
  evidence.checks.push('one Play Video click starts both tracks after preparation without a second play click')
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
  await page.locator('#back-detail').click()
  await page.locator('#detail').waitFor()
  await page.waitForTimeout(1000)
  assert.equal(await page.locator('#player').isVisible(), false)
  assert.equal((await snapshot()).videoPaused, true)
  assert.equal((await snapshot()).audioPaused, true)
  assert.equal(new URL(page.url()).origin, origin)
  evidence.checks.push('return from player remains on video detail without iframe re-entry or continued media')
  wrongAuthor = true
  await page.locator('#play-video').click()
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().phase === 'error')
  await page.locator('#back-detail').click()
  wrongAuthor = false
  slowSource = true
  await page.locator('#play-video').click()
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().phase === 'loading')
  await page.locator('#back-detail').click()
  releaseSource?.(); slowSource = false
  await page.waitForTimeout(500)
  assert.equal(await page.locator('#detail').isVisible(), true)
  evidence.checks.push('wrong author and slow-source cancellation return immediately without trapping the window')
  await page.locator('#play-video').click()
  await waitReady()
  await nativeCommand('Login')
  await page.waitForURL('https://passport.bilibili.com/**', { timeout: 15000 })
  loggedIn = true
  await page.waitForURL(`${origin}/**`, { timeout: 18000, waitUntil: 'domcontentloaded' })
  await waitReady()
  await page.locator('#detail-title').filter({ hasText: info.title }).waitFor({ state: 'attached' })
  assert.equal(await page.locator('#player').isVisible(), true)
  const account = JSON.parse(await nativeCommand('Account'))
  assert.ok(!account.loginVisible && account.nicknameVisible)
  evidence.checks.push('confirmed login fixture automatically returns to embedded detail and prepares selected video with nickname')
  await page.locator('#back-catalog').click()
  await page.locator('.video-row').waitFor()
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
  await page.locator(`[data-slug="${slug}"]`).click()
  await page.locator('#play-video').click(); await waitReady()
  await page.waitForFunction(() => !window.yaozhuPlayer.snapshot().videoPaused && !window.yaozhuPlayer.snapshot().audioPaused)
  evidence.close = JSON.parse(await nativeCommand('Close'))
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
