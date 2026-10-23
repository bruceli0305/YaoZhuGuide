const video = document.querySelector('#video')
const audio = document.querySelector('#audio')
const status = document.querySelector('#status')
const toggle = document.querySelector('#toggle')
const quality = document.querySelector('#quality')
const resolution = document.querySelector('#resolution')
const labels = { 80: '1080P', 64: '720P', 32: '480P', 16: '360P' }
let source
let generation = 0
let phase = 'idle'
let wanted = false
let buffering = false
let seeking = false
let starting = false
let corrections = 0

function show(message) {
  status.textContent = message
  toggle.textContent = wanted ? '暂停' : '播放'
  resolution.textContent = video.videoWidth ? `${video.videoWidth} × ${video.videoHeight}` : ''
}

function pause() {
  wanted = false
  video.pause()
  audio.pause()
  if (phase === 'ready') show('已暂停')
}

function fail(message) {
  phase = 'error'
  pause()
  toggle.disabled = true
  show(message)
}

function stop() {
  generation++
  phase = 'idle'
  pause()
  toggle.disabled = true
  quality.disabled = true
  for (const element of [video, audio]) { element.removeAttribute('src'); element.load() }
}

async function play() {
  if (phase !== 'ready' || starting) return
  const version = generation
  wanted = true
  buffering = false
  starting = true
  try {
    if (video.ended || audio.ended) await Promise.all([seekTo(video, 0), seekTo(audio, 0)])
    if (version !== generation || phase !== 'ready' || !wanted) return
    if (Math.abs(video.currentTime - audio.currentTime) > .1) audio.currentTime = video.currentTime
    await Promise.all([video.play(), audio.play()])
    if (version !== generation || !wanted) return
    show('正在播放')
  } catch (error) {
    if (version !== generation || phase !== 'ready' || !wanted) return
    if (error.name === 'AbortError' && (buffering || seeking || video.seeking || audio.seeking)) return
    pause()
    show('未能开始播放，请再次点击播放。')
  } finally {
    starting = false
    if (wanted && buffering) queueMicrotask(ready)
  }
}

function ready() {
  if (phase !== 'ready' || seeking || audio.seeking || video.seeking) return
  if (wanted && (buffering || video.paused || audio.paused) && video.readyState >= 3 && audio.readyState >= 3) {
    buffering = false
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
    const failure = () => finish(new Error('媒体轨道加载失败'))
    const timeout = setTimeout(() => finish(new Error('媒体轨道加载超时')), 15000)
    element.addEventListener('loadedmetadata', success, { once: true })
    element.addEventListener('error', failure, { once: true })
  })
}

function seekTo(element, position) {
  if (Math.abs(element.currentTime - position) < .02 && !element.seeking) return Promise.resolve()
  return new Promise((resolve, reject) => {
    const finish = error => {
      clearTimeout(timeout)
      element.removeEventListener('seeked', success)
      element.removeEventListener('error', failure)
      error ? reject(error) : resolve()
    }
    const success = () => finish()
    const failure = () => finish(new Error('媒体定位失败'))
    const timeout = setTimeout(() => finish(new Error('媒体定位超时')), 10000)
    element.addEventListener('seeked', success, { once: true })
    element.addEventListener('error', failure, { once: true })
    element.currentTime = position
  })
}

async function load(payload, qualityId = 80, position = 0, resume = false) {
  const version = ++generation
  phase = 'loading'
  pause()
  toggle.disabled = true
  quality.disabled = true
  buffering = false
  seeking = false
  show('正在加载视频…')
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
    video.src = track.url
    audio.src = payload.audio.url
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
    toggle.disabled = false
    quality.disabled = false
    show('视频已就绪，点击播放')
    if (resume) await play()
  } catch (error) {
    if (version === generation) fail(error.message)
  }
}

toggle.addEventListener('click', () => wanted ? pause() : void play())
quality.addEventListener('change', () => {
  void load(source, Number(quality.value), video.currentTime, wanted)
})
video.addEventListener('play', () => { if (phase === 'ready' && !wanted) void play() })
video.addEventListener('pause', () => {
  audio.pause()
  if (phase === 'ready' && !buffering && !seeking) { wanted = false; show('已暂停') }
})
video.addEventListener('volumechange', () => { audio.volume = video.volume; audio.muted = video.muted })
video.addEventListener('ratechange', () => { audio.playbackRate = video.playbackRate })
video.addEventListener('resize', () => show(status.textContent))
video.addEventListener('seeking', () => {
  if (phase !== 'ready') return
  seeking = true
  audio.pause()
  audio.currentTime = video.currentTime
  show('正在定位…')
})
video.addEventListener('seeked', () => { seeking = false; ready() })
audio.addEventListener('seeked', ready)
for (const element of [video, audio]) {
  element.addEventListener('canplay', ready)
  element.addEventListener('waiting', () => {
    if (phase !== 'ready' || !wanted || seeking || video.seeking || audio.seeking) return
    buffering = true
    video.pause()
    audio.pause()
    show('缓冲中…')
  })
  element.addEventListener('error', () => { if (phase === 'ready') fail('播放中断，请重新加载视频。') })
}
video.addEventListener('ended', () => { pause(); show('播放结束') })
audio.addEventListener('ended', () => { pause(); show('播放结束') })
window.addEventListener('pagehide', () => {
  generation++
  phase = 'closed'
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
    phase, wanted, buffering, seeking, corrections,
    selected: Number(quality.value),
    width: video.videoWidth, height: video.videoHeight,
    videoTime: video.currentTime, audioTime: audio.currentTime,
    videoPaused: video.paused, audioPaused: audio.paused,
    videoReady: video.readyState, audioReady: audio.readyState,
    videoRate: video.playbackRate, audioRate: audio.playbackRate,
    volume: audio.volume, muted: audio.muted,
    status: status.textContent,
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
