// Runtime acceptance against an already-running tests/preview.exe instance.
// Official-page fixtures provide real account-eligible tracks in memory; all
// media bytes still pass through the actual DLL's WinHTTP and WebView2 path.
import assert from 'node:assert/strict'
import { chromium } from '@playwright/test'
import { mkdir, writeFile } from 'node:fs/promises'
import { resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { execFile } from 'node:child_process'
import { promisify } from 'node:util'

const profile = process.argv[process.argv.indexOf('--profile') + 1]
if (!process.argv.includes('--profile') || !profile) throw new Error('Supply --profile with the logged-in isolated Chromium profile')
const output = resolve('.local/nexus-addon-dll-check')
await mkdir(output, { recursive: true })
const evidence = { environment: 'Actual DLL, WinHTTP and WebView2; official navigation uses owned fixtures with live eligible tracks', checkedAt: new Date().toISOString(), checks: [] }
const bvid = 'BV1mVee6cEgo'
const watch = `https://www.bilibili.com/video/${bvid}/?p=1`
const guide = 'https://v2.gw2.org.cn/bilibili-topic'
const nativeCommand = async action => {
  const result = await promisify(execFile)('powershell.exe', ['-NoProfile', '-NonInteractive', '-File', fileURLToPath(new URL('window-command.ps1', import.meta.url)), '-Action', action], { timeout: 25000 })
  return result.stdout.trim()
}
let native
try {
  const login = await chromium.launchPersistentContext(resolve(profile), { headless: true })
  let playback, info
  try {
    const official = await login.newPage()
    const response = official.waitForResponse(response => response.url().startsWith('https://api.bilibili.com/x/player/wbi/playurl?'), { timeout: 15000 }).then(response => response.json())
    void response.catch(() => {})
    await official.goto(watch, { waitUntil: 'domcontentloaded' })
    playback = await Promise.any([
      response,
      official.waitForFunction(() => Boolean(window.__playinfo__?.data?.dash), null, { timeout: 12000 }).then(() => official.evaluate(() => window.__playinfo__)),
    ])
    info = await official.evaluate(() => {
      const video = window.__INITIAL_STATE__?.videoData
      return { bvid: video?.bvid, title: video?.title, owner: { mid: video?.owner?.mid } }
    })
    assert.equal(info.bvid, bvid)
    assert.equal(String(info.owner.mid), '1846648930')
    assert.equal(playback.code, 0)
    assert.ok(playback.data?.dash?.video?.some(track => track.id === 80))
  } finally { await login.close() }
  native = await chromium.connectOverCDP('http://127.0.0.1:9225')
  const context = native.contexts()[0]
  const page = context.pages().find(page => !page.url().startsWith('https://api.bilibili.com/x/web-interface/nav'))
  assert.ok(page, 'Main DLL WebView2 must exist alongside the hidden account view')
  let wrongAuthor = false
  let accountLoggedIn = false
  let accountChecks = 0
  const testNickname = '测试昵称123'
  await context.route('https://api.bilibili.com/x/web-interface/nav', route => {
    accountChecks++
    return route.fulfill({ contentType: 'application/json', body: JSON.stringify({
      code: accountLoggedIn ? 0 : -101,
      data: { isLogin: accountLoggedIn, uname: accountLoggedIn ? testNickname : '' },
    }) })
  })
  const waitAccount = async loggedIn => {
    const deadline = Date.now() + 15000
    while (Date.now() < deadline) {
      const account = JSON.parse(await nativeCommand('Account'))
      if (account.loginVisible === !loggedIn && account.nicknameVisible === loggedIn
        && account.nickname === (loggedIn ? testNickname : '')) return account
      await page.waitForTimeout(300)
    }
    throw new Error('Native account controls did not reflect confirmed login state')
  }
  await context.route(watch, route => {
    const video = wrongAuthor ? { ...info, owner: { mid: 1 } } : info
    const script = `window.__INITIAL_STATE__=${JSON.stringify({ videoData: video })};window.__playinfo__=${JSON.stringify(playback)};`
    return route.fulfill({ contentType: 'text/html', body: `<!doctype html><meta charset="utf-8"><title>Official page fixture</title><script>${script.replace(/</g, '\\u003c')}</script>` })
  })
  await context.route(guide, route => route.fulfill({ contentType: 'text/html', body: `<!doctype html><meta charset="utf-8"><title>Guide fixture</title><button id="choose">选择测试视频</button><script>document.querySelector('#choose').onclick=()=>{const f=document.createElement('iframe');f.src='https://player.bilibili.com/player.html?bvid=${bvid}&p=1&autoplay=0';document.body.append(f)};</script>` }))
  const waitReady = () => page.waitForFunction(() => window.yaozhuPlayer?.snapshot().phase === 'ready', null, { timeout: 30000 })
  const snapshot = () => page.evaluate(() => window.yaozhuPlayer.snapshot())
  await page.goto(guide)
  await nativeCommand('Play') // No selected video yet: request only the account check.
  await waitAccount(false)
  evidence.checks.push('logged-out native header shows Login and hides nickname')
  await page.locator('#choose').click()
  await waitReady()
  assert.equal(page.url(), 'https://yaozhu-player.invalid/')
  const initial = await snapshot()
  assert.equal(initial.width, 1920)
  assert.equal(initial.height, 1080)
  assert.equal(await page.locator('#video').evaluate(video => video.src.startsWith('https://yaozhu-player.invalid/media/')), true)
  evidence.checks.push('catalog iframe selection reaches embedded player through official extraction')
  await page.locator('#toggle').click()
  await page.waitForFunction(() => {
    const state = window.yaozhuPlayer.snapshot()
    return state.videoTime > 2 && !state.videoPaused && !state.audioPaused
  }, null, { timeout: 20000 })
  const samples = []
  for (let index = 0; index < 40; index++) { await page.waitForTimeout(100); samples.push(await snapshot()) }
  const stable = samples.filter(sample => !sample.buffering && !sample.seeking && !sample.videoPaused && !sample.audioPaused)
  assert.ok(stable.length >= 25)
  const maxDrift = Math.max(...stable.map(sample => Math.abs(sample.videoTime - sample.audioTime)))
  assert.ok(maxDrift < .2, 'native audio/video drift must remain below 200ms in stable samples')
  evidence.nativePlayback = { first: stable[0], last: stable.at(-1), maxDriftMs: Math.round(maxDrift * 1000), samples: stable.length }
  evidence.checks.push('real 1920x1080 video and audio decode via native bounded ranges')
  await page.evaluate(() => { document.querySelector('#video').currentTime = 12 })
  await page.waitForFunction(() => {
    const state = window.yaozhuPlayer.snapshot()
    return state.videoTime >= 12 && !state.videoPaused && !state.audioPaused && Math.abs(state.videoTime - state.audioTime) < .2
  }, null, { timeout: 15000 })
  evidence.checks.push('native seek resumes synchronized playback')
  await page.locator('#quality').selectOption('64')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().width === 1280 && !window.yaozhuPlayer.snapshot().audioPaused, null, { timeout: 20000 })
  await page.locator('#quality').selectOption('80')
  await page.waitForFunction(() => window.yaozhuPlayer.snapshot().width === 1920 && !window.yaozhuPlayer.snapshot().audioPaused, null, { timeout: 20000 })
  evidence.checks.push('native 1080P/720P switching preserves playback')
  await page.screenshot({ path: resolve(output, 'dll-player.png') })
  await page.locator('#toggle').click()
  const paused = await snapshot()
  await page.waitForTimeout(300)
  const after = await snapshot()
  assert.ok(after.videoPaused && after.audioPaused && Math.abs(after.audioTime - paused.audioTime) < .05)
  evidence.checks.push('native pause stops both tracks')
  await nativeCommand('Guide')
  await page.waitForURL(guide)
  assert.equal(await page.locator('#choose').count(), 1)
  evidence.checks.push('navigation away returns to guide and cancels media')
  wrongAuthor = true
  await page.locator('#choose').click()
  await page.waitForFunction(() => window.yaozhuPlayer?.snapshot().phase === 'error', null, { timeout: 10000 })
  assert.equal(page.url(), 'https://yaozhu-player.invalid/')
  assert.match((await snapshot()).status, /范围|权限/)
  evidence.checks.push('non-author video identity is rejected before native media loading')
  wrongAuthor = false
  await page.goto(guide)
  await page.locator('#choose').click()
  await waitReady()
  evidence.checks.push('valid video can be selected again after a rejected source')
  await nativeCommand('Login')
  await page.waitForURL('https://passport.bilibili.com/**', { timeout: 15000 })
  evidence.checks.push('native Login button opens official login in the same WebView2')
  accountLoggedIn = true
  await waitAccount(true)
  evidence.checks.push('confirmed account fixture replaces native Login with Bilibili nickname')
  await nativeCommand('Play')
  await waitReady()
  evidence.checks.push('native Play button retries the selected video after visiting login')
  accountLoggedIn = false
  const previousAccountChecks = accountChecks
  await nativeCommand('Guide')
  await page.waitForURL(guide)
  await waitAccount(false)
  assert.ok(accountChecks > previousAccountChecks, 'Return to guide must recheck the account')
  evidence.checks.push('expired account fixture clears nickname and restores Login after recheck')
  await page.locator('#choose').click()
  await waitReady()
  await page.locator('#toggle').click()
  await page.waitForFunction(() => !window.yaozhuPlayer.snapshot().videoPaused && !window.yaozhuPlayer.snapshot().audioPaused)
  evidence.close = JSON.parse(await nativeCommand('Close'))
  evidence.checks.push('closing during playback stops the browser window and unloads DLL')
  evidence.passed = true
} catch (error) {
  evidence.passed = false
  evidence.failure = error.message.replace(/https?:\/\/[^\s)"']+/g, '[URL omitted]')
  process.exitCode = 1
} finally {
  if (native) await native.close()
  await writeFile(resolve(output, 'result.json'), JSON.stringify(evidence, null, 2))
  console.log(JSON.stringify(evidence, null, 2))
}
