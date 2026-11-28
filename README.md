# 小夭竺宝典（YaoZhuGuide）

Guild Wars 2 Nexus 插件，作者：协同学院。

## 2.0.0 原生版

当前版本使用原生播放器。构建和安装说明见 [原生版文档](nexus-addon/TyriaAtlasBrowser/native/README.md)，发行包使用 `package-native-release.ps1` 生成。下方文档适用于 1.x 版本。


【激战2的小夭竺】视频攻略大全。插件使用自有 Win32 窗口嵌入 WebView2，选集、列表、详情与播放器全部为 DLL 内嵌页面，通过协同学院现有接口读取数据，不再打开远程网站页面。

## 内嵌宝典与高清播放（源码 1.1.8）

默认使用浅色主题，右上角可切换浅色/深色，选择保存在本机，重新打开及登录返回后保留。切换主题不刷新页面或重新加载视频。

右上角“反馈建议”悬浮显示 `support@gw2.org.cn`，邮箱右侧的复制图标可复制地址；浮层和全部窗口控件不触发标题栏拖动。关闭按钮先停止音视频并立即隐藏窗口，再等待后台 HTTP 线程安全回收。媒体读取失败会记录阶段、原始 Win32 错误及上游 HTTP 状态，不记录签名地址或 Cookie；独立发布版写入原有 `YaoZhuGuide.log`，主仓开发版写入调试输出。


首次加载、拖动定位和等待缓冲时，视频中央显示加载动画及当前状态；等待超过 6 秒显示已等待秒数，恢复播放、退出或失败后隐藏。每次用户定位分别允许一次临时读取恢复，缓慢读取不再受旧版 5 秒窗口限制；持续失败会停止并显示错误，避免无限重试。

“本分类视频”使用向上展开的自有选集面板，支持搜索、当前项标记与键盘选择；列表在面板内滚动，适配浅色/深色，详情本身保持一屏。连续拖动进度时先暂停双轨，合并到最后一次定位后恢复原播放/暂停状态；拖动后的临时读取中断可在原位置自动恢复一次，权限失效仍需重新加载或登录。

1. 点击网页右上角“登录B站”，在 B 站官方页面登录。账号由插件自己的 WebView2 profile 保存在本机，系统浏览器的登录态不会自动迁入。
2. 确认登录后，“登录”自动替换为 B 站昵称，长昵称省略；账号失效或无法核验时恢复登录入口。
3. 在目录中选择选集，搜索列表并打开详情。播放器直接嵌入详情，左侧保留选集；点击“播放视频”后在隐藏页面解析轨道，不显示 B 站视频页。准备完成后开始播放；浏览器拒绝开始时可用画面内播放控件。只显示账号真实获得的兼容档位，最高 1080P；画面右上角切换清晰度，容器全屏仍保留选档，移除画面外播放按钮。
4. 详情采用固定一屏布局，视频自适应剩余高度；底部一行显示状态、本分类视频下拉列表和重新加载。选择其他视频后在详情内切换并播放；左侧当前分类入口回到视频列表，点击左上角“小夭竺宝典”回目录。标题下方“B站原视频”显示 BV 号，点击用电脑默认浏览器打开官方视频网页，插件保留当前详情。移除“全部选集”和“视频信息”按钮；准备中可立即退出，确认登录后自动返回原详情并准备已选视频，没有已选视频则回到目录。关闭窗口停止媒体并释放会话，重新打开保留浏览器登录态。

登录页仅保留官方登录区域，适配窗口且禁止滚动；拦截跳往其他页面的导航和弹窗。用户协议、隐私政策可在系统浏览器阅读，扫码、密码和短信登录仍由官方页面处理。小窗口可切换扫码与账号登录。

本轮只处理小夭竺（UID 1846648930）视频的第 1 P，多 P 切换暂缓。没有高清权限时不会虚构轨道。播放页 HTML/JS 内嵌 DLL，无需额外文件、播放器或本地服务；WinHTTP 只读取当前官方响应提供的 CDN 地址，分段不超过 1 MiB，不导出 Cookie、不上传账号或保存视频文件。

打开窗口、返回宝典和重试播放时核验账号；登录页每 5 秒、其他页面每 60 秒核验。昵称只保存在内存。新交互见[内嵌目录与详情](docs/embedded-library.md)及[播放器整理记录](docs/player-polish.md)，媒体边界见[高清播放验证](docs/hd-playback.md)。`release/` 内安装包仍为历史版本，本次仅更新源码，不创建新 Release。

## 功能

- 在 Nexus Quick Access 中显示“小夭竺宝典”图标。
- 图标内嵌于 DLL，无需额外下载 PNG。
- 点击图标打开或重新加载攻略页面。
- 窗口默认尺寸为 `1000×640`，并始终置于普通窗口前面。
- 原生标题栏在正常浏览时隐藏；网页顶栏合并登录/昵称、主题、透明度和窗口按钮，统一 30px 高度。透明度弹层提供 `30%`–`100%` 滑块，空白标题区域可拖动，窗口边缘可缩放。
- 手动关闭窗口会结束当前 WebView2 会话，停止页面媒体；再次点击图标会创建新会话。
- WebView2 用户数据保存到 `%LOCALAPPDATA%\YaoZhuGuide\WebView2`，不会把网页缓存写入插件目录。

目录数据源：

`https://v2.gw2.org.cn/api/internal/content/guides` 的目录、分类列表和精确详情。只读取 JSON 元数据，不加载网站 HTML/JavaScript，目标固定为本站 HTTPS 地址。

图标随 Nexus Quick Access 栏统一排列。与其他插件界面重叠时，在 Nexus 菜单（默认 `Ctrl+O`）的「选项 → 快速访问」中调整「位置」及 X/Y「补偿值」，或启用「垂直布局」；这些设置由 Nexus 保存。

## 仓库结构

```text
YaoZhuGuide.cpp          插件源码
BrowserPlayback.*       页面适配、账号昵称与播放生命周期
BrowserMediaTransport.* WinHTTP 有界媒体分段
BrowserInternal.h       主窗口与播放模块边界
YaoZhuGuide.sln          Visual Studio 解决方案
YaoZhuGuide.vcxproj      x64 DLL 工程
YaoZhuGuide.ini          默认配置
assets/                  Nexus Quick Access 图标
YaoZhuGuide.rc           DLL 内嵌图标资源
resource.h               内嵌图标与播放页资源 ID
playback-prototype/      内嵌的自有播放页 HTML/JS
tests/                   原生检查与独立 DLL 验证宿主
docs/                    实现与验收边界
fetch-webview2.nu        下载并解压 WebView2 C++ SDK
release/                 已验证的发布安装包
.github/workflows/       GitHub Release 工作流
```

`vendor/`、`build/` 和 `.vs/` 都是本地构建产物，不提交到仓库。

## 构建

要求：

- Windows
- Visual Studio C++ x64 工具链
- MSVC v145 与 Windows SDK 10.0.26100.0（包含 C++/WinRT、WinHTTP）
- PowerShell 和 Python 3（本地打包/校验使用；不随插件分发）
- Microsoft Edge WebView2 Runtime（运行插件的机器需要）

在仓库根目录执行：

```text
powershell -NoProfile -File fetch-webview2.ps1
msbuild YaoZhuGuide.sln /m /t:Rebuild /p:Configuration=Release /p:Platform=x64
```

输出文件：

```text
build\x64\Release\YaoZhuGuide.dll
```

Release 构建完成后，在 x64 Native Tools 命令行验证昵称数据、URL/Range、内嵌播放器/图标、默认地址、旧版 INI 迁移、Raidcore 签名和版本：

```bat
tests\build-checks.cmd
```

增加 `preview` 参数可编译独立验收宿主。`tests/verify-library.mjs` 供已有 Playwright 开发环境使用，要求本人登录的独立 Chromium profile 与手动启动的宿主；不是 DLL 依赖。宿主只在显式传入端口时开放本机调试，正式插件不主动开启调试端口。测试覆盖主题切换记忆及分类视频下拉切换；账号状态和第二视频来源使用 fixture，真实扫码登录及游戏内验收需分别进行。

## 配置与手动安装

只需将以下文件放到 Guild Wars 2 的 `addons` 目录：

```text
YaoZhuGuide.dll
```

配置文件示例：

```ini
[Browser]
Url=https://v2.gw2.org.cn/bilibili-topic
Opacity=100
```

`YaoZhuGuide.ini` 是可选文件；`Url` 保留为历史兼容配置，本版主窗口始终加载 DLL 内嵌目录，升级无需修改已有地址。账号 profile 和透明度配置继续保留，透明度支持 `30` 到 `100`。

插件不捆绑 WebView2 Runtime。目标机器需要先安装 Microsoft Edge WebView2 Runtime；启动时会先检测运行时。若缺失，插件会显示中文提示面板，可打开微软官方下载页面或重新检测；插件不会自动下载或执行安装程序，也不会把主页面改为系统浏览器。

诊断文件写入 `%LOCALAPPDATA%\YaoZhuGuide\YaoZhuGuide.log`，按 UTF-8 保存时间、进程/线程、状态和 HRESULT；日志超过 2 MiB 会自动截断。未处理异常会尽力生成 `%LOCALAPPDATA%\YaoZhuGuide\CrashDumps\*.dmp`，并继续交给 Nexus/游戏原有的崩溃处理流程。

## 自动更新与发布

从 1.1.8 起，DLL 使用 Nexus 的 GitHub 更新提供者（ABI 值 `2`），更新源为 `https://github.com/bruceli0305/YaoZhuGuide`。Nexus 按 Release 版本号检查更新并下载 `.dll` 附件；仅提交源码或上传 ZIP 不会形成可用更新。Nexus 自动更新开关、预发布偏好、GitHub 可达性和速率限制仍会影响检查结果，插件不自行启动下载线程或覆盖自身。

1.1.7 及更早版本是 `UP_None`，需要退出游戏后手动替换一次 1.1.8 DLL，后续才能使用此更新源。升级继续保留 INI、账号 profile、主题与透明度设置；账号信息和缓存不会进入发布包。稳定版本默认用于更新，预发布需用户在 Nexus 中主动允许。

在 x64 Native Tools PowerShell 中准备本地包（只构建、检查和打包，不推送、不发版）：

```powershell
.\package-release.ps1 -Version 1.1.8
```

脚本执行 Release 重建和原生 DLL 检查，核验真实 `GetAddonDef` 的签名、版本、Provider 和仓库地址，再在被 Git 忽略的 `build/release/v1.1.8/` 生成 DLL、ZIP、JSON 校验清单和 `SHA256SUMS.txt`。ZIP 只有根目录的 `YaoZhuGuide.dll`；`tests/verify-release.py` 校验版本、SHA-256、PE x64 DLL 和归档内容。无需将任何新二进制文件加入 Git。

正式发版还需要：

1. 提升源码与原生断言中的版本，本地构建和检查通过；可选准备 `docs/releases/vX.Y.Z.md`，否则 GitHub 自动生成发布说明。
2. 审核并提交源码；按仓库规则取得该次 Release 工作流的明确批准后，再推送对应的 `vX.Y.Z` 标签。
3. GitHub Actions 在干净的 Windows 2022 runner 恢复固定 WebView2 SDK，使用 MSVC v143 从标签源码重建 x64 DLL、运行原生和打包检查，全部通过后自动创建 Release，上传 `YaoZhuGuide.dll`、手动安装 ZIP 和 `SHA256SUMS.txt`。无需手动编译或上传附件；任一步失败都不发布。单个 Release 仅提供一个 `.dll` 资产，避免 Nexus 选错文件；实际发布后还需验证公开下载与游戏内更新。

协议依据：[Nexus Provider 定义](https://github.com/RaidcoreGG/Nexus/blob/main/Nexus/Host/Addons/AddEnum.h)、[GitHub 更新器](https://github.com/RaidcoreGG/Nexus/blob/main/Nexus/Host/Addons/Addon.cpp)。源码接入与本地打包通过不代表 Release 已发布或游戏内更新已验收。

发布包只包含 `YaoZhuGuide.dll`，不得包含 `vendor/`、`build/`、WebView2 用户数据目录或本地缓存。
