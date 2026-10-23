# 小夭竺宝典（YaoZhuGuide）

Guild Wars 2 Nexus 插件，作者：协同学院。

【激战2的小夭竺】视频攻略大全。插件使用自有 Win32 窗口嵌入 WebView2。视频与官方登录在插件内打开，其他普通 HTTP/HTTPS 新窗口链接交给系统浏览器。

## 高清播放（源码 1.1.0）

1. 点击标题栏“登录”，在 B 站官方页面登录。账号由插件自己的 WebView2 profile 保存在本机，系统浏览器的登录态不会自动迁入。
2. 确认登录后，“登录”自动替换为 B 站昵称，长昵称省略；账号失效或无法核验时恢复登录入口。
3. 点击“宝典”选择视频；已选择视频时点击标题栏“播放”可重新准备。页面只显示当前账号实际获得的兼容档位，最高 1080P，支持暂停、拖进度、音量、倍速与清晰度切换。
4. 点击“宝典”返回选集；关闭窗口停止两条媒体轨道，重新打开保留浏览器登录态。

本轮只处理小夭竺（UID 1846648930）视频的第 1 P，多 P 切换暂缓。没有高清权限时不会虚构轨道。播放页 HTML/JS 内嵌 DLL，无需额外文件、播放器或本地服务；WinHTTP 只读取当前官方响应提供的 CDN 地址，分段不超过 1 MiB，不导出 Cookie、不上传账号或保存视频文件。

打开窗口、返回宝典和重试播放时核验账号；登录页每 5 秒、其他页面每 60 秒核验。昵称只保存在内存。实现边界与本机验证结果见 [高清播放验证](docs/hd-playback.md)。源码已升级，`release/` 内安装包仍为历史版本，本次没有创建新 Release。

## 功能

- 在 Nexus Quick Access 中显示“小夭竺宝典”图标。
- 图标内嵌于 DLL，无需额外下载 PNG。
- 点击图标打开或重新加载攻略页面。
- 窗口默认尺寸为 `1000×640`，并始终置于普通窗口前面。
- 标题栏提供透明度滑块，范围为 `30%`–`100%`。
- 手动关闭窗口会结束当前 WebView2 会话，停止页面媒体；再次点击图标会创建新会话。
- WebView2 用户数据保存到 `%LOCALAPPDATA%\YaoZhuGuide\WebView2`，不会把网页缓存写入插件目录。

默认页面：

<https://v2.gw2.org.cn/bilibili-topic>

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
- Nushell
- Microsoft Edge WebView2 Runtime（运行插件的机器需要）

在仓库根目录执行：

```text
nu fetch-webview2.nu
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

增加 `preview` 参数可编译独立验收宿主。`tests/verify-dll.mjs` 供已有 Playwright 开发环境使用，要求本人登录的独立 Chromium profile 与手动启动的宿主；不是 DLL 依赖。宿主只在显式传入端口时开放本机调试，正式插件不主动开启调试端口。账号状态测试使用 fixture，真实扫码登录及游戏内验收需分别进行。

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

`YaoZhuGuide.ini` 是可选文件；已有同名 INI 中的自定义地址优先于 DLL 默认地址。旧版安装包的默认攻略地址会自动转到专题首页。只接受 `http://` 和 `https://` URL；无效地址会回退到默认页面。透明度支持 `30` 到 `100`。

插件不捆绑 WebView2 Runtime。目标机器需要先安装 Microsoft Edge WebView2 Runtime；启动时会先检测运行时。若缺失，插件会显示中文提示面板，可打开微软官方下载页面或重新检测；插件不会自动下载或执行安装程序，也不会把主页面改为系统浏览器。

诊断文件写入 `%LOCALAPPDATA%\YaoZhuGuide\YaoZhuGuide.log`，按 UTF-8 保存时间、进程/线程、状态和 HRESULT；日志超过 2 MiB 会自动截断。未处理异常会尽力生成 `%LOCALAPPDATA%\YaoZhuGuide\CrashDumps\*.dmp`，并继续交给 Nexus/游戏原有的崩溃处理流程。

## 发布

正式发布前需要完成：

1. 在 Raidcore Addon Library 确认插件项目和分配的签名 `0xEA4022D7`。
2. 提升插件版本后创建对应的 Git tag 和 GitHub Release。
3. 发布只包含 DLL 的安装包，并验证 Nexus 新安装和版本更新。

当前源码使用分配的签名和 `UP_None`；仓库可以用于源码和手动安装，不依赖插件内自动更新。

发布包只包含 `YaoZhuGuide.dll`，不得包含 `vendor/`、`build/`、WebView2 用户数据目录或本地缓存。
