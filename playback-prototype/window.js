// Owned controls for the embedded page and the official login layout adapter.
(() => {
  const own = location.origin === 'https://yaozhu-player.invalid'
  const login = location.origin === 'https://passport.bilibili.com' && /^\/(?:login|pc\/passport\/login)\/?$/.test(location.pathname)
  if ((!own && !login) || window.top !== window || !window.chrome?.webview) return
  const native = message => window.chrome.webview.postMessage(message)
  let opacity = 100, maximized = false
  const style = `
    .window-host button,.window-host .opacity-menu summary{box-sizing:border-box;height:30px!important;min-height:30px!important;max-height:30px!important;font-size:12px;line-height:20px}
    .window-actions{display:flex;align-items:center;gap:3px;flex-shrink:0;font:12px/1.5 system-ui;color:var(--muted,#526171)}
    .window-action{display:grid;place-items:center;min-height:30px!important;width:30px;min-width:30px;padding:5px!important;border:0!important;border-radius:5px;background:transparent!important;color:inherit;font:inherit;cursor:pointer}
    .window-action:hover{background:var(--hover,#e7eeeb)!important}.window-action.window-close:hover{background:#c94040!important;color:#fff}
    .window-actions svg{width:15px;height:15px;fill:none;stroke:currentColor;stroke-width:1.5;stroke-linecap:round;stroke-linejoin:round}
    .opacity-menu{position:relative;margin-right:5px}
    .opacity-menu summary{display:flex;align-items:center;gap:5px;min-height:30px;padding:3px 7px;border:1px solid var(--line,#d7e0e6);border-radius:6px;cursor:pointer;list-style:none;white-space:nowrap}
    .opacity-menu summary::-webkit-details-marker{display:none}
    .opacity-menu output{min-width:31px;text-align:right;font-variant-numeric:tabular-nums}
    .opacity-panel{position:absolute;right:0;top:calc(100% + 8px);z-index:50;display:grid;gap:8px;box-sizing:border-box;width:210px;padding:14px;border:1px solid var(--line,#d7e0e6);border-radius:9px;background:var(--panel,#fff);box-shadow:0 8px 26px #0002}
    .opacity-panel input{box-sizing:border-box;width:100%;min-width:0;padding:0;border:0;background:transparent;accent-color:var(--accent,#08745a)}
    .opacity-hint{font-size:11px;color:var(--muted,#526171)}
    .feedback-contact{position:relative;flex-shrink:0;margin-right:3px}
    .feedback-trigger{display:flex;align-items:center;justify-content:center;gap:5px;min-width:30px;padding:3px 8px!important;border:1px solid var(--line,#d7e0e6);border-radius:6px;background:transparent;color:inherit;font:inherit;cursor:pointer}
    .feedback-trigger:hover{background:var(--hover,#e7eeeb)}
    .feedback-popover{position:absolute;right:0;top:calc(100% + 8px);z-index:80;display:grid;gap:5px;min-width:232px;padding:12px 14px;border:1px solid var(--line,#d7e0e6);border-radius:9px;background:var(--panel,#fff);color:var(--text,#17303f);box-shadow:0 8px 26px #0002;opacity:0;visibility:hidden;transform:translateY(-3px);transition:opacity .12s,transform .12s,visibility .12s}
    .feedback-popover::before{content:'';position:absolute;left:0;right:0;bottom:100%;height:10px}
    .feedback-contact:hover .feedback-popover,.feedback-contact:focus-within .feedback-popover{opacity:1;visibility:visible;transform:translateY(0)}
    .feedback-caption{font-size:11px;color:var(--muted,#526171)}.feedback-address-row{display:flex;align-items:center;gap:10px}.feedback-address{font-size:13px;font-weight:500;white-space:nowrap;user-select:text}.feedback-copy{display:grid;place-items:center;width:30px;min-width:30px;padding:5px!important;border:1px solid var(--line,#d7e0e6);border-radius:5px;background:transparent;color:var(--muted,#526171);cursor:pointer}.feedback-copy:hover{background:var(--hover,#e7eeeb);color:var(--accent,#08745a)}
    @media(max-width:680px){.feedback-trigger{width:26px;min-width:26px;padding:5px!important}.feedback-text{display:none}.feedback-contact{margin-right:1px}}
    @media(prefers-reduced-motion:reduce){.feedback-popover{transition:none}}
    .window-host{user-select:none}
    @media(max-width:900px){.opacity-caption{display:none}}
    @media(max-width:680px){.window-actions{gap:1px}.window-action{width:26px;min-width:26px}.opacity-menu{margin-right:2px}.opacity-menu summary{padding:3px 4px;gap:2px}.opacity-menu summary>svg{display:none}}
  `
  function mount(header) {
    if (!header || header.querySelector('.window-actions')) return
    if (!document.getElementById('yaozhu-window-style')) {
      const node = document.createElement('style'); node.id = 'yaozhu-window-style'; node.textContent = style; document.head.append(node)
    }
    header.classList.add('window-host')
    const actions = document.createElement('div'); actions.className = 'window-actions'
    actions.innerHTML = `<div class="feedback-contact"><button type="button" class="feedback-trigger" aria-label="反馈建议" aria-controls="feedback-email"><svg viewBox="0 0 20 20" aria-hidden="true"><rect x="2.5" y="4" width="15" height="12" rx="2"/><path d="m3 5 7 5 7-5"/></svg><span class="feedback-text">反馈建议</span></button><div id="feedback-email" class="feedback-popover" role="group" aria-label="反馈邮箱"><span class="feedback-caption">反馈邮箱</span><div class="feedback-address-row"><strong class="feedback-address">support@gw2.org.cn</strong><button type="button" class="feedback-copy" aria-label="复制邮箱" title="复制邮箱"><svg viewBox="0 0 20 20" aria-hidden="true"><rect x="7" y="7" width="10" height="10" rx="2"/><path d="M12 7V5a2 2 0 0 0-2-2H5a2 2 0 0 0-2 2v5a2 2 0 0 0 2 2h2"/></svg></button></div></div></div><details class="opacity-menu"><summary aria-label="调整窗口透明度"><svg viewBox="0 0 20 20" aria-hidden="true"><circle cx="10" cy="10" r="6.5"/><path d="M10 3.5v13M10 3.5a6.5 6.5 0 0 1 0 13" fill="currentColor"/></svg><span class="opacity-caption">透明度</span><output class="opacity-value">100%</output></summary><label class="opacity-panel"><span>窗口透明度</span><input class="window-opacity" type="range" min="30" max="100" step="1" value="100" aria-label="窗口透明度"><span class="opacity-hint">30% — 100%</span></label></details><button type="button" class="window-action window-minimize" aria-label="最小化" title="最小化"><svg viewBox="0 0 20 20" aria-hidden="true"><path d="M4 10h12"/></svg></button><button type="button" class="window-action window-maximize" aria-label="最大化" title="最大化"><svg viewBox="0 0 20 20" aria-hidden="true"><rect x="4" y="4" width="12" height="12" rx="1"/></svg></button><button type="button" class="window-action window-close" aria-label="关闭窗口" title="关闭窗口"><svg viewBox="0 0 20 20" aria-hidden="true"><path d="m5 5 10 10M15 5 5 15"/></svg></button>`
    header.append(actions)
    const copy = actions.querySelector('.feedback-copy')
    const copyIcon = copy.innerHTML
    copy.onclick = async () => {
      try {
        await navigator.clipboard.writeText('support@gw2.org.cn')
        copy.innerHTML = '<svg viewBox="0 0 20 20" aria-hidden="true"><path d="m4 10 4 4 8-8"/></svg>'
        copy.setAttribute('aria-label', '邮箱已复制'); copy.title = '邮箱已复制'
      } catch { copy.setAttribute('aria-label', '复制失败，请选中邮箱手动复制'); copy.title = '复制失败，请选中邮箱手动复制' }
    }
    actions.querySelector('.feedback-contact').addEventListener('pointerenter', () => { copy.innerHTML = copyIcon; copy.setAttribute('aria-label', '复制邮箱'); copy.title = '复制邮箱' })
    const menu = actions.querySelector('.opacity-menu'), slider = actions.querySelector('.window-opacity'), value = actions.querySelector('.opacity-value')
    slider.value = String(opacity); value.textContent = `${opacity}%`
    slider.oninput = () => { opacity = Number(slider.value); value.textContent = `${opacity}%`; native(`window:opacity:${opacity}`) }
    slider.onchange = () => native('window:save-opacity')
    actions.querySelector('.window-minimize').onclick = () => native('window:minimize')
    actions.querySelector('.window-maximize').onclick = () => native('window:maximize')
    actions.querySelector('.window-close').onclick = event => {
      event.currentTarget.disabled = true
      event.currentTarget.setAttribute('aria-label', '正在关闭')
      // Stop owned media before native teardown waits for in-flight reads.
      try { window.yaozhuPlayer?.stop() } finally { native('window:close') }
    }
    header.addEventListener('pointerdown', event => {
      if (event.button === 0 && event.detail < 2 && !event.target.closest('.window-actions,button,a,input,select,summary,details,label')) native('window:drag')
    })
    header.addEventListener('dblclick', event => { if (!event.target.closest('.window-actions,button,a,input,select,summary,details,label')) native('window:maximize') })
    document.addEventListener('pointerdown', event => { if (!menu.contains(event.target)) menu.open = false })
    document.addEventListener('keydown', event => { if (event.key === 'Escape') menu.open = false })
    native('window:ready')
  }
  window.chrome.webview.addEventListener('message', event => {
    const data = event.data
    if (Number.isInteger(data?.windowOpacity)) {
      opacity = Math.max(30, Math.min(100, data.windowOpacity))
      for (const slider of document.querySelectorAll('.window-opacity')) slider.value = String(opacity)
      for (const value of document.querySelectorAll('.opacity-value')) value.textContent = `${opacity}%`
    }
    if (typeof data?.windowMaximized === 'boolean') {
      maximized = data.windowMaximized
      for (const button of document.querySelectorAll('.window-maximize')) { button.setAttribute('aria-label', maximized ? '还原窗口' : '最大化'); button.title = maximized ? '还原窗口' : '最大化' }
    }
  })
  window.yaozhuWindowChrome = { mount }
  document.addEventListener('DOMContentLoaded', () => { if (own) mount(document.querySelector('.top')) }, { once: true })
})();
