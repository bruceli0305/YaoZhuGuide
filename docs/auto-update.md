# Nexus 自动更新接入 1.1.8

2026-10-25，当前状态：源码和本地验证完成，远端发布工作流尚未执行。

## 更新合同

保留 Raidcore 签名 `0xEA4022D7` 和 API v6。`GetAddonDef` 导出版本 `1.1.8.0`、GitHub Provider ABI 值 `2`、仓库地址 `https://github.com/bruceli0305/YaoZhuGuide`；两个源码工作区一致。Nexus 负责 Release 检查、版本选择、DLL 下载和安装，本插件不实现独立更新线程或覆盖自身。

依据 2026-10-25 核对的 [Provider 枚举](https://github.com/RaidcoreGG/Nexus/blob/main/Nexus/Host/Addons/AddEnum.h)、[API v1–6 定义](https://github.com/RaidcoreGG/Nexus/blob/main/Nexus/Host/Addons/Definitions/AddonDefV1.h)、[GitHub 更新器](https://github.com/RaidcoreGG/Nexus/blob/main/Nexus/Host/Addons/Addon.cpp)：Nexus 从 Release 列表挑选符合用户预发布偏好的较新版本，选择其中第一个 `.dll` 附件。因此本仓每个稳定 Release 只提供一个 x64 `YaoZhuGuide.dll`，ZIP 不能替代这个附件。

1.1.7 及更早版本没有更新源，需退出游戏手动安装一次 1.1.8。后续更新受 Nexus 自动更新选项、网络与 GitHub 限流影响；INI、账号 profile、主题和透明度不进入发布包。

## 从源码自动发行

推送稳定 `vX.Y.Z` 标签触发独立仓库 Release 工作流，Windows 2022 runner 下载现有固定版本 WebView2 SDK 1.0.4191.47，通过 MSVC v143 重建 x64 DLL，检查真实导出定义和内嵌资源、执行离线媒体失败检查，再生成 ZIP、JSON 清单和 SHA-256。所有产物留在忽略的 `build/release/vX.Y.Z/`，不要求用户提交或手动上传二进制文件。

所有检查通过后自动创建 GitHub Release 草稿，上传原始 DLL、手动安装 ZIP 和 `SHA256SUMS.txt`；上传全部成功才公开，失败时不会提前暴露不完整版本。发布说明优先读取 `docs/releases/vX.Y.Z.md`，缺失则由 GitHub 自动生成。普通分支 push 不触发该工作流；每次发版执行仍需按仓库 AGENTS.md 单独批准。

本地可用 `package-release.ps1 -Version X.Y.Z` 复现；原生版本必须与标签一致，校验失败立即停止，不发布。历史 `release/` 里的旧 ZIP 是旧版记录，当前流程不读取它们。

## 验证与限制

- 两工作区 Release x64 构建和原生 DLL 检查通过，校验真实 `GetAddonDef` 的签名、1.1.8.0 版本、Provider=2、精确仓库地址。
- 在 `.local/yaozhu-update-release-check/source/` 从 37 个源码文件重建，未复制 vendor、build、账号 profile 或旧 ZIP；恢复 NuGet SDK、使用 MSVC 14.44/v143 编译、原生及媒体检查、自动 ZIP/清单/校验和生成均通过。
- 6 项 Python 包测试通过，覆盖正确提取、错误版本/更新源、哈希篡改、额外文件/路径、错误架构及预发布标签拒绝。YAML 结构和各工作流 PowerShell 块解析通过。
- 发版前检查补充修复：只处理当前媒体确实已结束的 ended 事件，主动暂停清除缓冲等待，账号请求失败保留上次验证昵称，确认退出才清空。5 项实际 player.js 状态回归（离线媒体夹具）通过；原生账号解析增加未知、明确退出及有效昵称检查。修复后重新完成 MSVC v143 构建、原生及媒体检查、打包和 6 项包测试。
- 没有运行远端 CI、推送标签或创建 Release；GitHub runner 实际执行、公开资产下载和游戏内 Nexus 升级尚未验收。视频媒体间歇失败沿用原有排查边界，状态回归不代表真实扫码或长视频稳定性验收。
