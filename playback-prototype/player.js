const video = document.querySelector('#video')
const audio = document.querySelector('#audio')
const status = document.querySelector('#status')
const quality = document.querySelector('#quality')
const resolution = document.querySelector('#resolution')
const loading = document.querySelector('#player-loading')
let loadingStarted = 0, loadingTimer

function updateLoading() {
  const busy = phase === 'loading' || (phase === 'ready' && (seeking || buffering || starting))
  loading.hidden = !busy
  video.closest('.screen').setAttribute('aria-busy', String(busy))
  if (!busy) { clearInterval(loadingTimer); loadingTimer = undefined; loadingStarted = 0; return }
  if (!loadingStarted) loadingStarted = performance.now()
  document.querySelector('#loading-text').textContent = seeking ? '正在定位…' : buffering ? '正在缓冲…' : status.textContent
  const elapsed = Math.floor((performance.now() - loadingStarted) / 1000)
  document.querySelector('#loading-hint').textContent = elapsed >= 6 ? `网络较慢，已等待 ${elapsed} 秒` : phase === 'loading' ? '正在连接视频资源' : '请稍候，即将继续播放'
  if (!loadingTimer) loadingTimer = setInterval(updateLoading, 1000)
}

const labels = { 80: '1080P', 64: '720P', 32: '480P', 16: '360P' }
let source
let generation = 0
let phase = 'idle'
let wanted = false
let buffering = false
let seeking = false
let starting = false
let corrections = 0
let seekTimer, seekDeadline, seekRetries = 0, seekEpoch = 0, lastSeekAt = -Infinity, lastSeekTarget = 0, recoveries = 0

function clearSeek() {
  clearTimeout(seekTimer)
  clearTimeout(seekDeadline)
  seekTimer = seekDeadline = undefined
  ++seekEpoch
  seeking = false
}

function mediaUrl(value, epoch) {
  const url = new URL(value, location.href)
  if (url.origin === location.origin && url.pathname.startsWith('/media/')) {
    url.searchParams.set('epoch', String(epoch))
    return url.href
  }
  return value
}

function recoverSeek() {
  // A slow unbuffered seek remains eligible until it settles. Each new user
  // seek has one recovery; reloading itself never replenishes that budget.
  if (phase !== 'ready' || !source || seekRetries >= 1 ||
      (!seeking && !buffering && !video.seeking && performance.now() - lastSeekAt > 5000)) return false
  const qualityId = Number(quality.value), resume = wanted
  const target = seeking ? lastSeekTarget : video.currentTime
  ++seekRetries
  recoveries++
  void load(source, qualityId, target, resume, true)
  return true
}

function scheduleSeek(delay = 100) {
  clearTimeout(seekTimer)
  const version = generation, epoch = seekEpoch
  seekTimer = setTimeout(async () => {
    seekTimer = undefined
    if (version !== generation || epoch !== seekEpoch || phase !== 'ready' || video.seeking) return
    try {
      await seekTo(audio, video.currentTime)
      if (version !== generation || epoch !== seekEpoch || phase !== 'ready') return
      seeking = false
      lastSeekAt = performance.now()
      buffering = wanted
      if (wanted) ready()
      else { clearTimeout(seekDeadline); show('已暂停') }
    } catch (error) {
      if (version !== generation || epoch !== seekEpoch || phase !== 'ready') return
      if (!recoverSeek()) fail(error.message)
    }
  }, delay)
}


function show(message) {
  document.querySelector('#player').dataset.phase = phase
  document.querySelector('#player-cover').hidden = phase !== 'idle'
  video.controls = phase === 'ready'
  status.textContent = message
  status.title = message
  updateLoading()
  resolution.textContent = video.videoWidth ? `${video.videoWidth} × ${video.videoHeight}` : ''
}

function pause() {
  wanted = false
  buffering = false
  if (!seeking) clearTimeout(seekDeadline)
  video.pause()
  audio.pause()
  if (phase === 'ready') show('已暂停')
}

function fail(message) {
  phase = 'error'
  clearSeek()
  pause()
  show(message)
}

function stop() {
  generation++
  phase = 'idle'
  clearSeek()
  recoveries = seekRetries = 0
  starting = buffering = false
  lastSeekAt = -Infinity
  pause()
  quality.disabled = true
  for (const element of [video, audio]) { element.removeAttribute('src'); element.load() }
  const placeholder = document.createElement('option')
  placeholder.textContent = '清晰度'
  placeholder.value = ''
  quality.replaceChildren(placeholder)
  resolution.textContent = ''
  show('准备就绪')
}

async function play() {
  if (phase !== 'ready') return
  wanted = true
  if (seeking || starting) return
  const version = generation, epoch = seekEpoch
  buffering = false
  starting = true
  video.preload = audio.preload = 'auto'
  show('正在开始播放…')
  try {
    if (video.ended || audio.ended) await Promise.all([seekTo(video, 0), seekTo(audio, 0)])
    if (version !== generation || epoch !== seekEpoch || phase !== 'ready' || !wanted) return
    if (Math.abs(video.currentTime - audio.currentTime) > .1) audio.currentTime = video.currentTime
    await Promise.all([video.play(), audio.play()])
    if (version !== generation || epoch !== seekEpoch || !wanted) return
    clearTimeout(seekDeadline)
    show('正在播放')
  } catch (error) {
    if (version !== generation || epoch !== seekEpoch || phase !== 'ready' || !wanted) return
    if (error.name === 'AbortError' && (buffering || seeking || video.seeking || audio.seeking)) return
    pause()
    show('未能开始播放，请再次点击播放。')
  } finally {
    if (version !== generation) return
    starting = false
    updateLoading()
    if (wanted && (buffering || video.paused || audio.paused)) queueMicrotask(ready)
  }
}

function ready() {
  if (phase !== 'ready' || seeking || starting || audio.seeking || video.seeking) return
  if (wanted && (buffering || video.paused || audio.paused) && video.readyState >= 3 && audio.readyState >= 3) {
    void play()
  }
}

function waitForMetadata(element) {
  return new Promise((resolve, reject) => {
    const finish = error => {
      clearTimeout(timeout)
      element.removeEventListener('loadedmetadata', success)
      element.removeEventListener('error', failure)
      error ? reject(error) : resolve()
    }
    const success = () => finish()
    const failure = () => { if (element.error) finish(new Error('媒体轨道加载失败')) }
    const timeout = setTimeout(() => finish(new Error('媒体轨道加载超时')), 15000)
    element.addEventListener('loadedmetadata', success, { once: true })
    element.addEventListener('error', failure)
  })
}

function seekTo(element, position) {
  if (element.error) return Promise.reject(new Error('媒体定位失败'))
  if (Math.abs(element.currentTime - position) < .02 && !element.seeking) return Promise.resolve()
  return new Promise((resolve, reject) => {
    const finish = error => {
      clearTimeout(timeout)
      element.removeEventListener('seeked', success)
      element.removeEventListener('error', failure)
      error ? reject(error) : resolve()
    }
    const success = () => finish()
    const failure = () => { if (element.error) finish(new Error('媒体定位失败')) }
    const timeout = setTimeout(() => finish(new Error('媒体定位超时')), 10000)
    element.addEventListener('seeked', success, { once: true })
    element.addEventListener('error', failure)
    element.currentTime = position
  })
}

async function load(payload, qualityId = 80, position = 0, resume = false, recovery = false) {
  const version = ++generation
  phase = 'loading'
  clearSeek()
  if (!recovery) { recoveries = seekRetries = 0; lastSeekAt = -Infinity }
  starting = false
  pause()
  quality.disabled = true
  buffering = false
  seeking = false
  show(recovery ? '正在恢复播放…' : '正在加载视频…')
  source = payload
  const track = payload.video.find(track => track.quality === qualityId)
  if (!track) return fail('当前视频或账号没有这个清晰度的可用轨道。')
  document.querySelector('#title').textContent = payload.title
  quality.replaceChildren(...payload.video.map(track => {
    const option = document.createElement('option')
    option.value = String(track.quality)
    option.textContent = labels[track.quality] ?? String(track.quality)
    return option
  }))
  quality.value = String(qualityId)
  try {
    const metadata = Promise.all([waitForMetadata(video), waitForMetadata(audio)])
    video.preload = audio.preload = position > 0 ? 'auto' : 'metadata'
    video.src = mediaUrl(track.url, version)
    audio.src = mediaUrl(payload.audio.url, version)
    video.load()
    audio.load()
    await metadata
    if (version !== generation) return
    const target = Math.min(position, Math.max(0, Math.min(video.duration, audio.duration) - .1))
    await Promise.all([seekTo(video, target), seekTo(audio, target)])
    if (version !== generation) return
    audio.volume = video.volume
    audio.muted = video.muted
    audio.playbackRate = video.playbackRate
    phase = 'ready'
    quality.disabled = false
    show('准备就绪')
    if (resume) await play()
  } catch (error) {
    if (version === generation) fail(error.message)
  }
}

const fullscreen = document.querySelector('#fullscreen-video')
fullscreen.addEventListener('click', async () => {
  try {
    if (document.fullscreenElement) await document.exitFullscreen()
    else await video.closest('.screen').requestFullscreen()
  } catch { show('暂时无法全屏，请稍后重试。') }
})
document.addEventListener('fullscreenchange', () => {
  const active = Boolean(document.fullscreenElement)
  fullscreen.setAttribute('aria-pressed', String(active))
  fullscreen.setAttribute('aria-label', active ? '退出全屏' : '进入全屏')
})
quality.addEventListener('change', () => {
  void load(source, Number(quality.value), video.currentTime, wanted)
})
video.addEventListener('play', () => { if (phase === 'ready' && !wanted) void play() })
video.addEventListener('pause', () => {
  // pause events are queued: a buffering pause can arrive after play() has
  // already resumed. It must not cancel that newer playback intent.
  if (!video.paused) return
  audio.pause()
  if (phase === 'ready' && !buffering && !seeking && !video.seeking) { wanted = false; show('已暂停') }
})
video.addEventListener('volumechange', () => { audio.volume = video.volume; audio.muted = video.muted })
video.addEventListener('ratechange', () => { audio.playbackRate = video.playbackRate })
video.addEventListener('resize', () => show(status.textContent))
video.addEventListener('seeking', () => {
  if (phase !== 'ready') return
  seeking = true
  buffering = false
  ++seekEpoch
  seekRetries = 0
  clearTimeout(seekDeadline)
  const version = generation, epoch = seekEpoch
  seekDeadline = setTimeout(() => {
    if (version !== generation || epoch !== seekEpoch || phase !== 'ready') return
    if (!recoverSeek()) fail('视频定位超时，请重新加载。')
  }, 20000)
  lastSeekAt = performance.now()
  lastSeekTarget = video.currentTime
  video.pause()
  audio.pause()
  show('正在定位…')
  scheduleSeek()
})
video.addEventListener('seeked', () => { if (phase === 'ready' && seeking) scheduleSeek(80); else ready() })

audio.addEventListener('seeked', ready)
for (const element of [video, audio]) {
  element.addEventListener('canplay', ready)
  element.addEventListener('waiting', () => {
    if (phase !== 'ready' || !wanted || seeking || video.seeking || audio.seeking) return
    buffering = true
    video.pause()
    audio.pause()
    show('缓冲中…')
    clearTimeout(seekDeadline)
    const version = generation, epoch = seekEpoch
    seekDeadline = setTimeout(() => {
      if (version !== generation || epoch !== seekEpoch || phase !== 'ready' || !wanted || !buffering) return
      if (!recoverSeek()) fail('视频缓冲超时，请重新加载。')
    }, 20000)
  })
  element.addEventListener('error', () => {
    if (phase !== 'ready' || !element.error) return
    if ((element.error.code >= 1 && element.error.code <= 3) && recoverSeek()) return
    fail('播放中断，请重新加载视频。')
  })
}
for (const element of [video, audio]) {
  element.addEventListener('ended', () => {
    // Like pause/error, ended can be queued by a source that was just replaced.
    if (phase !== 'ready' || !element.ended) return
    pause()
    show('播放结束')
  })
}
window.addEventListener('pagehide', () => {
  generation++
  phase = 'closed'
  clearSeek()
  updateLoading()
  pause()
  for (const element of [video, audio]) { element.removeAttribute('src'); element.load() }
})

setInterval(() => {
  if (phase !== 'ready' || !wanted || buffering || seeking || video.paused || audio.paused || video.seeking || audio.seeking) return
  if (Math.abs(video.currentTime - audio.currentTime) > .12) {
    corrections++
    audio.currentTime = video.currentTime
  }
}, 100)

// The host adapter supplies only one video's short-lived, account-eligible
// tracks. Authentication and requests remain outside this owned player page.
window.yaozhuPlayer = {
  load,
  pause,
  stop,
  snapshot: () => ({
    phase, wanted, buffering, seeking, corrections, recoveries,
    selected: Number(quality.value),
    width: video.videoWidth, height: video.videoHeight,
    videoTime: video.currentTime, audioTime: audio.currentTime,
    videoPaused: video.paused, audioPaused: audio.paused,
    videoReady: video.readyState, audioReady: audio.readyState,
    videoRate: video.playbackRate, audioRate: audio.playbackRate,
    volume: audio.volume, muted: audio.muted,
    status: status.textContent, loading: !loading.hidden,
  }),
}

// The DLL serves these same embedded assets from its private origin. It sends
// only session-local media aliases; signed CDN URLs never enter this page.
if (window.chrome?.webview) {
  window.chrome.webview.addEventListener('message', event => {
    window.dispatchEvent(new CustomEvent('yaozhu-native', { detail: event.data }))
    if (event.data?.view === 'guide') { stop(); return }
    if (event.data?.loading) { stop(); phase = 'loading'; show('正在准备视频…'); return }
    if (event.data?.error) { fail(event.data.error); return }
    const payload = event.data
    if (payload?.video?.length && payload.audio) void load(payload, payload.video[0].quality, 0, payload.autoplay === true)
  })
  document.title = '小夭竺宝典'
}
