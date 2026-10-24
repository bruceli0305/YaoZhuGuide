// A local layout adapter only. Official scripts still perform authentication;
// credentials, QR payloads and cookies never cross the native message bridge.
(() => {
  if (location.origin !== 'https://passport.bilibili.com' || !/^\/(?:login|pc\/passport\/login)\/?$/.test(location.pathname)) return
  const css = `
    html,body{margin:0!important;padding:0!important;min-width:0!important;width:100%!important;height:100%!important;overflow:hidden!important;overscroll-behavior:none;background:#f3f5f8!important}
    #biliMainHeader,#biliMainFooter,#app>.top-header{display:none!important}
    #app{box-sizing:border-box!important;padding-top:44px!important;width:100%!important;min-width:0!important;height:100vh!important;overflow:hidden!important}
    #app-main{display:flex!important;align-items:center!important;justify-content:center!important;margin:0!important;padding:0!important;width:100%!important;min-width:0!important;height:100%!important}
    .login_wp{position:relative!important;box-sizing:border-box!important;width:960px!important;height:auto!important;min-height:0!important;margin:0!important;padding:28px 30px 22px!important;border:1px solid #e0e5ec;border-radius:14px;background:#fff!important;box-shadow:0 14px 50px #20334b12}
    .login__main{position:relative!important;box-sizing:border-box!important;width:900px!important;margin:0!important;padding:0!important}
    .login-protocol{position:static!important;box-sizing:border-box!important;width:900px!important;margin:22px 0 0!important;padding:0!important;line-height:22px!important}
    .third-party-login-wrapper{display:none!important}.login-pwd .btn_wp{display:flex!important;gap:0!important}.login-pwd .btn_wp>*{flex:1!important;width:auto!important}
    .yaozhu-login-modes{display:none;gap:8px;margin:0 0 22px}
    .yaozhu-login-modes button{flex:1;border:1px solid #d7e1e9;border-radius:7px;background:#f6f8fb;color:#637584;padding:9px;font:14px/1.5 system-ui;cursor:pointer}
    .yaozhu-login-modes button[aria-pressed=true]{background:#e5f5fb;color:#1598c1;border-color:#b6dfed}
    @media(max-width:680px){.login_wp{width:440px!important;padding:22px 20px!important}.login__main,.login-protocol{width:400px!important}.login__main{height:auto!important;min-height:0!important;display:flex!important;justify-content:center!important}.main__middle-line{display:none!important}.main__left,.main__right{width:400px!important;margin:0!important}.yaozhu-login-modes{display:flex}body[data-yaozhu-login-mode=scan] .main__right,body[data-yaozhu-login-mode=account] .main__left{display:none!important}}
  `
  const headerCss = `
    .yaozhu-window-header{position:fixed;inset:0 0 auto;height:44px;z-index:1000;display:flex;align-items:center;gap:12px;box-sizing:border-box;padding:0 12px;border-bottom:1px solid #d7e0e6;background:#f6f8fa;color:#1f2937;font:14px/1.5 system-ui}
    .yaozhu-window-header>strong{flex:1;white-space:nowrap}
    .yaozhu-window-header>.login-return{flex-shrink:0;min-height:30px;padding:4px 9px;border:1px solid #d7e0e6;border-radius:6px;background:transparent;color:#526171;font:12px/1.5 system-ui;cursor:pointer}
  `
  let scheduled = false
  const apply = () => {
    scheduled = false
    if (!document.head || !document.body) return
    if (!document.getElementById('yaozhu-login-style')) {
      const style = document.createElement('style'); style.id = 'yaozhu-login-style'; style.textContent = css + headerCss
      document.head.append(style)
      document.body.dataset.yaozhuLoginMode = 'scan'
    }
    if (!document.querySelector('.yaozhu-window-header')) {
      const header = document.createElement('header'); header.className = 'yaozhu-window-header'
      header.innerHTML = '<strong>小夭竺宝典</strong><button class="login-return" type="button">返回宝典</button>'
      header.querySelector('button').onclick = () => window.chrome?.webview?.postMessage('guide')
      document.body.prepend(header)
      window.yaozhuWindowChrome?.mount(header)
    }
    const panel = document.querySelector('.login_wp')
    if (!panel) return
    if (!panel.querySelector('.yaozhu-login-modes')) {
      const modes = document.createElement('div'); modes.className = 'yaozhu-login-modes'
      for (const [mode, label] of [['scan', '扫码登录'], ['account', '账号 / 短信登录']]) {
        const button = document.createElement('button'); button.type = 'button'; button.textContent = label
        button.dataset.mode = mode; button.setAttribute('aria-pressed', String(mode === document.body.dataset.yaozhuLoginMode))
        button.onclick = () => {
          document.body.dataset.yaozhuLoginMode = mode
          for (const other of modes.children) other.setAttribute('aria-pressed', String(other === button))
          schedule()
        }
        modes.append(button)
      }
      panel.prepend(modes)
    }
    // Account registration/recovery and third-party portals are separate pages.
    // Keep the original QR instructions, password/SMS tabs and legal notices.
    for (const node of panel.querySelectorAll('.login-pwd .btn_wp>*,.login-pwd .form__item .clickable')) {
      if (/注册|忘记密码/.test(node.textContent.trim())) node.style.display = 'none'
    }
    panel.style.zoom = '1'
    const scale = Math.min(1, (innerWidth - 24) / panel.offsetWidth, (innerHeight - 68) / panel.offsetHeight)
    panel.style.zoom = String(Math.max(.3, scale))
    window.scrollTo(0, 0)
  }
  const schedule = () => { if (!scheduled) { scheduled = true; requestAnimationFrame(apply) } }
  new MutationObserver(schedule).observe(document, { childList: true, subtree: true })
  addEventListener('resize', schedule)
  addEventListener('DOMContentLoaded', schedule, { once: true })
  schedule()
})()
