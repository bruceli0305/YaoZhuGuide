import './player.js'

const $ = id => document.getElementById(id)
const native = message => window.chrome?.webview?.postMessage(message)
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
  playerVisible = false
  document.body.classList.remove('player-mode')
  $('player').hidden = true; $('library').hidden = false; $('mobile-categories').hidden = false
  window.yaozhuPlayer.stop()
}
function showPlayer() {
  playerVisible = true
  document.body.classList.add('player-mode')
  $('player').hidden = false; $('library').hidden = true; $('mobile-categories').hidden = true
  $('title').textContent = detail?.title || '正在准备视频…'
}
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
async function openCategory(key, preserveHash = false) {
  if (!validCategory(key)) return
  const item = categories.find(item => item.category === key)
  if (!item) return
  if (!preserveHash || !playerVisible) showLibrary()
  selected = item; detail = undefined; entries = []
  $('video-search').value = ''; displayCategories(); displayList(); state('正在读取视频…')
  if (!preserveHash) history.replaceState(null, '', `#/${key}`)
  const { signal, current } = stopRequest()
  $('library').setAttribute('aria-busy', 'true')
  try {
    const data = cache.get(key) || await read(`/catalog/${key}`, signal)
    if (current !== version) return
    cache.set(key, data)
    entries = Array.isArray(data.entries) ? data.entries.filter(item => item.category === key && validSlug(item.slug) && typeof item.title === 'string') : []
    if (!playerVisible) displayList()
  } catch (error) { if (current === version && error.name !== 'AbortError') state(error.message, () => void openCategory(key)) }
  finally { if (current === version) $('library').setAttribute('aria-busy', 'false') }
}
async function openDetail(slug, preservePlayer = false) {
  if (!selected || !validSlug(slug)) return
  if (!preservePlayer) showLibrary()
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
    $('detail-category').textContent = category.title
    $('detail-title').textContent = data.title
    $('detail-description').textContent = data.description || ''
    const info = data.bilibili
    $('detail-meta').replaceChildren(element('span', '', info.creatorName || '激战2的小夭竺'), element('span', '', date(info.publicationTime)))
    $('parts').replaceChildren(...(Array.isArray(info.parts) ? info.parts : []).map(part => { const row = element('div', 'part'); row.append(element('span', '', `P${part.partNo} · ${part.partTitle}`), element('span', '', part.partNo === 1 ? '可播放' : '暂不支持切P')); return row }))
    state(''); $('detail').hidden = false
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
$('back-list').onclick = () => { stopRequest(); detail = undefined; showLibrary(); history.replaceState(null, '', `#/${selected.category}`); displayList() }
$('play-video').onclick = playSelected
$('retry-video').onclick = playSelected
$('login-video').onclick = () => native('login')
$('back-detail').onclick = () => { native('guide'); showLibrary() }
$('back-catalog').onclick = () => { native('guide'); if (selected) { detail = undefined; showLibrary(); displayList() } else home() }
window.addEventListener('yaozhu-native', event => {
  if (typeof event.detail?.loggedIn === 'boolean') {
    $('login-video').disabled = event.detail.loggedIn
    $('login-video').textContent = event.detail.loggedIn ? 'B站账号已登录' : '登录B站'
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
