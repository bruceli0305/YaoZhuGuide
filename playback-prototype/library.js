import './player.js'

const $ = id => document.getElementById(id)
const native = message => window.chrome?.webview?.postMessage(message)
const themeKey = 'yaozhu-theme'
function applyTheme(value, persist = false) {
  const dark = value === 'dark'
  const theme = dark ? 'dark' : 'light'
  document.documentElement.dataset.theme = theme
  $('theme-toggle').setAttribute('aria-pressed', String(dark))
  $('theme-toggle').setAttribute('aria-label', dark ? '切换为浅色模式' : '切换为深色模式')
  $('theme-label').textContent = dark ? '深色' : '浅色'
  if (persist) { try { localStorage.setItem(themeKey, theme) } catch {} }
}
let savedTheme
try { savedTheme = localStorage.getItem(themeKey) } catch {}
applyTheme(savedTheme)
$('theme-toggle').onclick = () => applyTheme(document.documentElement.dataset.theme === 'dark' ? 'light' : 'dark', true)
let categories = [], entries = [], selected, detail, request, version = 0, playerVisible = false
const cache = new Map()
const validCategory = value => /^bilibili-1846648930-c-\d{1,20}$/.test(value)
const validSlug = value => /^bilibili-bv[a-z0-9]{10}$/.test(value)
const element = (tag, className, text) => { const node = document.createElement(tag); node.className = className; if (text !== undefined) node.textContent = text; return node }
const date = value => { const time = new Date(value); return Number.isNaN(time.getTime()) ? '' : time.toLocaleDateString('zh-CN') }

function state(message, retry) {
  const panel = $('library-state')
  panel.replaceChildren(element('p', '', message))
  panel.hidden = !message
  if (retry) { const button = element('button', '', '重试'); button.type = 'button'; button.onclick = retry; panel.append(button) }
}
async function read(path, signal) {
  const response = await fetch(path, { signal, cache: 'no-store' })
  if (!response.ok) throw new Error(response.status === 404 ? '内容暂时不可用' : '读取失败，请检查网络后重试')
  return response.json()
}
function stopRequest() { request?.abort(); request = new AbortController(); ++version; return { signal: request.signal, current: version } }
function showLibrary() {
  closeVideoPicker()
  playerVisible = false
  document.body.classList.remove('player-mode', 'inline-player-mode')
  $('player').hidden = true; $('library').hidden = false; $('mobile-categories').hidden = false
  window.yaozhuPlayer.stop()
  if (detail) mountPlayer(false)
}
function mountPlayer(active) {
  playerVisible = active
  document.body.classList.add('player-mode', 'inline-player-mode')
  if ($('player').parentElement !== $('detail-player-slot')) $('detail-player-slot').append($('player'))
  $('player').hidden = false; $('library').hidden = false; $('mobile-categories').hidden = false
  $('browse').hidden = true; $('detail').hidden = false
  $('title').textContent = detail?.title || '正在准备视频…'
}
function showPlayer() { mountPlayer(true) }
function displayCategories() {
  const query = $('category-search').value.trim().toLowerCase()
  $('categories').replaceChildren(...categories.filter(item => item.title.toLowerCase().includes(query)).map(item => {
    const button = element('button', 'category'); button.type = 'button'; button.dataset.category = item.category
    button.setAttribute('aria-current', String(item.category === selected?.category))
    button.append(element('span', '', item.title), element('span', 'count', item.count))
    button.onclick = () => void openCategory(item.category)
    return button
  }))
  $('category-count').textContent = String(categories.length)
  const all = element('option', '', '全部选集'); all.value = ''
  $('mobile-categories').replaceChildren(all, ...categories.map(item => { const option = element('option', '', item.title); option.value = item.category; return option }))
  $('mobile-categories').value = selected?.category || ''
}
function displayList() {
  $('browse').hidden = false; $('detail').hidden = true
  $('heading').textContent = selected?.title || '全部选集'
  $('intro').textContent = selected ? `${entries.length} 个视频` : '选择选集，查找需要的视频'
  const query = $('video-search').value.trim().toLowerCase()
  const rows = (selected ? entries : categories).filter(item => `${item.title} ${item.description || ''}`.toLowerCase().includes(query))
  $('results').className = selected ? 'list' : 'grid'
  $('results').replaceChildren(...rows.map((item, index) => {
    const button = element('button', selected ? 'video-row' : 'collection-card'); button.type = 'button'
    if (selected) {
      button.dataset.slug = item.slug
      const copy = element('span', 'row-copy'); copy.append(element('strong', '', item.title), element('span', 'muted', date(item.publishedAt) || `视频 ${index + 1}`))
      button.append(element('span', 'video-icon', '▶'), copy, element('span', 'arrow', '›'))
      button.onclick = () => void openDetail(item.slug)
    } else {
      button.dataset.collection = item.category
      button.append(element('h3', '', item.title), element('span', 'count', `${item.count} 个视频  →`))
      button.onclick = () => void openCategory(item.category)
    }
    return button
  }))
  state(rows.length ? '' : '没有找到符合条件的内容')
}
function closeVideoPicker(restoreFocus = false) {
  $('category-video-menu').hidden = true
  $('category-videos').setAttribute('aria-expanded', 'false')
  if (restoreFocus && !($('category-videos').disabled)) $('category-videos').focus()
}
function renderVideoOptions() {
  const query = $('category-video-search').value.trim().toLowerCase()
  const rows = entries.map((item, index) => ({ ...item, index })).filter(item => item.title.toLowerCase().includes(query))
  $('video-picker-count').textContent = query ? `${rows.length} / ${entries.length}` : `${entries.length} 个视频`
  $('video-picker-empty').hidden = rows.length > 0
  $('category-video-options').replaceChildren(...rows.map(item => {
    const row = element('button', 'video-picker-option'); row.type = 'button'; row.dataset.slug = item.slug; row.title = item.title
    const current = item.slug === detail?.slug
    row.setAttribute('role', 'option'); row.setAttribute('aria-selected', String(current)); row.tabIndex = current ? 0 : -1
    row.append(element('span', 'video-picker-number', String(item.index + 1).padStart(2, '0')), element('span', 'video-picker-title', item.title))
    if (current) row.append(element('span', 'video-picker-current', '当前'))
    row.onclick = event => { void selectCategoryVideo(item.slug, event.detail === 0) }
    return row
  }))
}
function displayVideoPicker() {
  const picker = $('category-videos')
  $('category-video-search').value = ''
  const index = entries.findIndex(item => item.slug === detail?.slug)
  const title = index >= 0 ? `${index + 1}. ${entries[index].title}` : '请选择视频'
  $('category-video-current').textContent = title
  picker.title = title
  picker.dataset.slug = detail?.slug || ''
  picker.disabled = !entries.length
  $('video-picker-heading').textContent = selected?.title || '本分类视频'
  renderVideoOptions()
}
function openVideoPicker(focusOption = false) {
  if (!entries.length || !detail) return
  $('category-video-search').value = ''
  renderVideoOptions()
  const menu = $('category-video-menu'), picker = $('category-videos'), rect = picker.getBoundingClientRect()
  const width = Math.min(560, innerWidth - 24, Math.max(360, rect.width))
  const height = Math.min(360, rect.top - 20)
  menu.style.width = `${width}px`
  menu.style.maxHeight = `${height}px`
  menu.style.left = `${Math.max(12, Math.min(rect.right - width, innerWidth - width - 12))}px`
  menu.style.bottom = `${innerHeight - rect.top + 8}px`
  menu.hidden = false
  picker.setAttribute('aria-expanded', 'true')
  const current = $('category-video-options').querySelector('[aria-selected=true]')
  if (current) current.scrollIntoView({ block: 'nearest' })
  if (focusOption) (current || $('category-video-options').firstElementChild)?.focus()
  else $('category-video-search').focus()
}
async function selectCategoryVideo(slug, restoreFocus = false) {
  closeVideoPicker(restoreFocus)
  const category = selected?.category
  if (!entries.some(item => item.slug === slug) || slug === detail?.slug) return
  await openDetail(slug)
  if (selected?.category === category && detail?.slug === slug) { playSelected(); if (restoreFocus) $('category-videos').focus() }
}
async function openCategory(key, preserveHash = false) {
  if (!validCategory(key)) return
  const item = categories.find(item => item.category === key)
  if (!item) return
  selected = item; detail = undefined; entries = []
  if (!preserveHash || !playerVisible) { native('guide'); showLibrary() }
  $('video-search').value = ''; displayCategories(); displayList(); state('正在读取视频…')
  if (!preserveHash) history.replaceState(null, '', `#/${key}`)
  const { signal, current } = stopRequest()
  $('library').setAttribute('aria-busy', 'true')
  try {
    const data = cache.get(key) || await read(`/catalog/${key}`, signal)
    if (current !== version) return
    cache.set(key, data)
    entries = Array.isArray(data.entries) ? data.entries.filter(item => item.category === key && validSlug(item.slug) && typeof item.title === 'string') : []
    displayVideoPicker()
    if (!playerVisible) displayList()
  } catch (error) { if (current === version && error.name !== 'AbortError') state(error.message, () => void openCategory(key)) }
  finally { if (current === version) $('library').setAttribute('aria-busy', 'false') }
}
async function openDetail(slug, preservePlayer = false) {
  if (!selected || !validSlug(slug)) return
  if (!preservePlayer) { detail = undefined; native('guide'); showLibrary() }
  const category = selected
  const { signal, current } = stopRequest()
  $('browse').hidden = true; $('detail').hidden = true; state('正在读取视频详情…')
  history.replaceState(null, '', `#/${category.category}/${slug}`)
  $('library').setAttribute('aria-busy', 'true')
  try {
    const data = await read(`/catalog/${category.category}/${slug}`, signal)
    if (current !== version) return
    if (!/^BV[a-zA-Z0-9]{10}$/.test(data.bilibili?.bvid)) throw new Error('视频信息不完整，请重试')
    detail = data
    displayVideoPicker()
    native(`select:${data.bilibili.bvid}`)
    $('detail-category').textContent = category.title
    $('detail-title').textContent = data.title
    $('detail-title').title = data.title
    const info = data.bilibili
    const original = element('a', 'original-video', `B站原视频 · ${info.bvid} ↗`)
    original.href = `https://www.bilibili.com/video/${info.bvid}/`
    original.target = '_blank'; original.rel = 'noopener noreferrer'
    original.id = 'original-video'
    original.onclick = event => { if (window.chrome?.webview) { event.preventDefault(); native(`open-original:${info.bvid}`) } }
    $('detail-meta').replaceChildren(element('span', '', info.creatorName || '激战2的小夭竺'), element('span', '', date(info.publicationTime)), original)
    state(''); $('detail').hidden = false
    mountPlayer(playerVisible)
  } catch (error) { if (current === version && error.name !== 'AbortError') state(error.message, () => void openDetail(slug)) }
  finally { if (current === version) $('library').setAttribute('aria-busy', 'false') }
}
function home() {
  if (!categories.length) { void initialize(); return }
  stopRequest(); selected = undefined; detail = undefined; entries = []
  showLibrary(); $('video-search').value = ''; history.replaceState(null, '', '#/'); displayCategories(); displayList()
}
function playSelected() { if (!detail) return; showPlayer(); native(`play:${detail.bilibili.bvid}`) }
$('category-search').oninput = displayCategories
$('video-search').oninput = displayList
$('mobile-categories').onchange = event => event.target.value ? void openCategory(event.target.value) : home()
$('home').onclick = () => { native('guide'); home() }
$('play-video').onclick = playSelected
$('retry-video').onclick = playSelected
$('login-video').onclick = () => native('login')
$('back-detail').onclick = () => { native('guide'); showLibrary() }
$('category-videos').onclick = () => $('category-video-menu').hidden ? openVideoPicker() : closeVideoPicker()
$('category-videos').onkeydown = event => { if (event.key === 'ArrowDown' || event.key === 'ArrowUp') { event.preventDefault(); openVideoPicker(true) } }
$('close-video-picker').onclick = () => closeVideoPicker(true)
$('category-video-search').oninput = renderVideoOptions
$('category-video-menu').onkeydown = event => {
  const options = [...$('category-video-options').children]
  const index = options.indexOf(document.activeElement)
  if (event.key === 'Escape') { event.preventDefault(); event.stopPropagation(); closeVideoPicker(true) }
  else if (event.key === 'Tab') closeVideoPicker(true)
  else if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
    event.preventDefault()
    const next = index < 0 ? (event.key === 'ArrowDown' ? 0 : options.length - 1) : (index + (event.key === 'ArrowDown' ? 1 : -1) + options.length) % options.length
    options[next]?.focus()
  } else if ((event.key === 'Home' || event.key === 'End') && index >= 0) { event.preventDefault(); options[event.key === 'Home' ? 0 : options.length - 1]?.focus() }
  else if (event.key === 'Enter' && document.activeElement === $('category-video-search')) { event.preventDefault(); if (options.length) void selectCategoryVideo(options[0].dataset.slug, true) }
}
document.addEventListener('pointerdown', event => { if (!$('category-video-menu').contains(event.target) && !$('category-videos').contains(event.target)) closeVideoPicker() })
window.addEventListener('resize', () => closeVideoPicker())
window.addEventListener('yaozhu-native', event => {
  if (typeof event.detail?.loggedIn === 'boolean') {
    $('login-video').disabled = event.detail.loggedIn
    $('login-label').textContent = event.detail.loggedIn ? (event.detail.nickname || 'B站已登录') : '登录B站'
    $('login-video').title = $('login-label').textContent
    $('login-video').setAttribute('aria-label', $('login-label').textContent)
  }
  if (event.detail?.view === 'guide') showLibrary()
  else if (event.detail?.loading || event.detail?.video?.length || event.detail?.error) showPlayer()
})
async function initialize() {
  const { signal, current } = stopRequest()
  try {
    const data = await read('/catalog', signal)
    if (current !== version) return
    categories = Array.isArray(data.categories) ? data.categories.filter(item => validCategory(item.category) && typeof item.title === 'string') : []
    displayCategories(); displayList()
    const [key, slug] = location.hash.slice(2).split('/')
    if (validCategory(key)) { await openCategory(key, true); if (validSlug(slug)) await openDetail(slug, playerVisible) }
  } catch (error) { if (error.name !== 'AbortError') state(error.message, () => void initialize()) }
  finally { if (current === version) $('library').setAttribute('aria-busy', 'false') }
}
window.yaozhuLibrary = { snapshot: () => ({ categories: categories.length, entries: entries.length, category: selected?.category, slug: detail?.slug, playerVisible }) }
native('ready')
void initialize()
