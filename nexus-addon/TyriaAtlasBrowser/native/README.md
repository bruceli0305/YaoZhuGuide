# 小夭竺宝典原生版 2.0.3

原生 DLL 从 Nexus 快捷栏打开 ImGui 窗口。左侧选集树可以展开并搜索离线目录中的视频，搜索框支持 Windows 中文输入法，确认选词后立即筛选。右侧在固定的播放器区域下方显示当前视频信息。打开原视频会在系统浏览器定位到所选分 P。网络与 JSON 投影在后台完成，切换视频时只接收最新选择的详情，关闭窗口会取消请求。

点击画面可暂停或继续，控制栏提供定位、音量、倍速、清晰度、鼠标透传和插件内全屏。音量滑块显示 0%–100%，点击扬声器可静音并恢复静音前的音量。切换清晰度会重新缓冲，并保留进度、播放或暂停状态、倍速及音量。全屏收起选集树与详情，把当前插件内容区留给视频和控制栏。透传默认用 `Alt+Shift+P` 切换，在 Nexus 的按键绑定中修改 `KB_YAOZHUGUIDE_MOUSE_PASSTHROUGH`。点击 Nexus 快捷栏图标或插件配置页的「恢复宝典鼠标交互」也会关闭透传。窗口不透明度可在 Nexus 的插件配置页调整，范围为 20%–100%，保存于 Nexus 提供的插件数据目录。独立预览通过窗口系统菜单的「插件配置」打开对应配置，使用单独的本机预览设置，并可更改本次运行的组合键。

正式版沿用现有插件签名和 Nexus 更新源，输出到 `build/native/YaoZhuGuide.dll`。独立预览构建关闭自动更新。安装时用正式 DLL 替换游戏 `addons` 目录中的旧版。

Esc 可照常关闭游戏地图。通过标题栏关闭宝典会停止播放，本次插件运行期间再次打开会保留搜索词、选集和选中的分 P，并缓冲到原进度，等待手动播放。

## 构建和验证

在 x64 Visual Studio 开发者命令行中，从本目录执行以下命令。构建复用仓库内的 Dear ImGui 1.80 和 Windows SDK。

```bat
msbuild Guide.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild Guide.vcxproj /p:Configuration=Release /p:Platform=x64 /p:TestHost=true
..\build\native\GuideHost.exe ..\build\native\YaoZhuGuide.dll
```

宿主调用 DLL 的 Nexus ABI 和 ImGui 渲染回调，使用 D3D11 WARP 与现网只读目录接口。可传入长度至少 5 秒、最高 1080p 的本地自有 AVC/AAC 测试卡 MP4，验证 Media Foundation 帧输出和控制。

```bat
..\build\native\GuideHost.exe ..\build\native\YaoZhuGuide.dll D:\test\owned-av-test.mp4
```

媒体验证采用系统解码器。后台线程通过 WIC 准备最新画面，渲染线程上传到 ImGui 使用的 D3D11 动态纹理。本地文件测试静音运行，覆盖合封装音视频、播放时钟、暂停、前后定位、半速与关闭释放。实机游戏环境的音画同步和帧上传开销由游戏内验收覆盖。

分轨宿主测试使用独立的本地 AVC 和 AAC 分片 MP4。Media Foundation 聚合两条轨道，使用同一个播放时钟。命令最后一个参数是已知的测试片时长，单位为毫秒。测试检查音视频轨道、D3D11 像素、暂停、前后定位、实际半速和关闭释放。

```bat
..\build\native\GuideHost.exe --split D:\test\owned-video.mp4 D:\test\owned-audio.mp4 8000
```

构建独立预览 DLL 后，可以在左右分栏中实际播放本地测试片。

```bat
msbuild Guide.vcxproj /p:Configuration=Release /p:Platform=x64 /p:InteractivePreview=true
..\build\native\GuideHost.exe ..\build\native\YaoZhuGuidePreview.dll --interactive D:\test\owned-av-test.mp4
```

## B 站接入

左侧选集和视频标题使用 `catalog-v1.json` 离线目录。首次运行从 DLL 内置的已发布目录载入，之后优先读取 Nexus 插件数据目录中的本机快照。后台每 5 分钟对比协同学院目录，优先更新新增选集和数量变化的选集，每 6 小时复核全部选集以发现同数量的替换或改名。刷新失败会保留上次有效的列表，成功同步会按现网目录移除已下架项目。点击视频后的详情、授权校验和播放仍需要联网。

普通原生 DLL 和独立预览均可播放当前已发布授权目录中的视频。进入详情会预先缓冲当前选中的分 P。点一次画面或播放按钮即可播放，缓冲期间点击会在就绪后开始。首次预载使用本次刚取到的目录详情，稍后重试或切换分 P 会重新核对目录条目。每次取流都核对 B 站创作者及所选分 P。WinHTTP 并发读取音视频首段，每次读取至多 1 MiB，在内存中向 Media Foundation 提供可定位的字节流。选择「在 B 站打开」可从浏览器查看原页。

首段之后按 512 KiB 缓存，连续读取或预取可合并到一个最大 1 MiB 的请求。两轨分别保留最近读取的数据块，视频流提前预取后续数据。定位读取优先于排队的预取。拖动进度条松手后执行定位，切换位置时丢弃定位前后台尚未显示的画面。

选集栏和 Nexus 插件配置都有 B 站扫码入口。登录后选集栏显示 B 站 UID，账号弹窗显示昵称和 UID。登录 Cookie 只用于本次插件运行，留在内存，不进入配置文件或日志。清晰度列表来自当前分 P 实际返回的兼容视频轨道，未登录最高 480P，登录后可按视频和账号支持情况选择最高 1080P。

B 站请求默认由 DLL 使用 WinHTTP 直连。遇到超时、DNS 解析失败或连接中断时，尝试由独立的 `CoSNetwork.exe` 进程直连。播放器在成功取得首段音视频后，会在本次插件运行期间优先复用这条线路。播放中发生网络中断时尝试切换一次并恢复进度。B 站明确返回的 HTTP 拒绝和视频校验失败会正常显示，避免在两条线路上重复请求。扫码登录的轮询沿用生成二维码时的线路。

需要助手时才从 [协同学院下载入口](https://gw2.org.cn/downloads/plugins/cos-network/latest) 获取并启动。DLL 核对内置 SHA-256 后保存到插件数据目录的 `network/<SHA-256>/`，通过私有管道通信，后续复用已校验的文件。主地址下载失败或文件哈希不符时，会尝试按 SHA-256 获取匹配的文件。卸载插件时关闭子进程。

宝典目录和助手本体下载使用系统代理。接管整台电脑流量的加速模式也可能影响助手。

构建 DLL 会同步生成 `CoSNetwork.exe`，并在 `build/native/network-upload/` 内准备好版本化下载目录和 `.latest`。发版时先上传 `downloads/plugins/cos-network/<SHA-256>/CoSNetwork.exe`，核对公开下载文件的 SHA-256，再更新 `.latest` 并分发相匹配的 DLL。

播放失败后，可在 Nexus 的「日志」中筛选 `YaoZhuGuide`，或在游戏目录的 `addons\Nexus\Nexus.log` 中搜索该频道。日志记录失败阶段、HTTP 状态、B 站返回码、WinHTTP 错误号或播放器 HRESULT，供定位目录、取流、音视频下载和解码问题。请只提供该频道的相关几行。

`GuideHost.exe --probe-bilibili-480` 从游戏进程外测试 `BV12NhC62EVk` P1 的匿名 480P 首帧，打印所处阶段和结果。可追加 `--system-proxy` 测试系统代理路径。游戏内外对照时，在同一台电脑上测试，保持加速器设置一致。

对比 `connection operation=video-view` 行可看到 HTTP 版本、WinHTTP 观察到的地址类型和远端地址指纹。指纹用于对照 TCP 对端，无法显示隧道之后的公网出口。若 412 响应是带数值 `code` 的短 JSON，日志也会记录该错误码。

`GuideHost.exe --probe-bilibili-dns` 记录系统 DNS 返回的 IPv4 地址指纹，并对已发布样本分别发出默认解析和指定系统 DNS 候选的匿名 HTTPS 详情请求。检查 `dns-default` 与 `dns-selected` 的 HTTP 状态和 `peer_tag`。

可给 `--probe-bilibili-dns` 追加已验证的 B 站 API 公网 IPv4。诊断只把该地址用于 `api.bilibili.com` 的匿名详情请求，并继续使用域名校验证书。日志中的 `dns-reference` 记录 HTTP 状态，`reference-match` 记录实际对端是否符合指定地址。

`GuideHost.exe --online-bilibili` 使用已登记的 `BV1mVee6cEgo` P1 检查原生取流和完整播放。`GuideHost.exe --bilibili-login-check <本地二维码.pgm>` 额外验证扫码后的高画质，生成的二维码文件用于当前测试。`GuideHost.exe --online-check` 和 `--interactive-remote` 保留私有 stdin 测试入口，预置地址只使用一次。
