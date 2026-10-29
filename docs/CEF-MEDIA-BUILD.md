# 媒体版 CEF：运行、SDK 复用与内核构建

## 默认 IDE 运行入口已使用媒体版

先彻底退出旧宿主；如果游戏加载过旧覆盖组件，同时重启该游戏，再运行：

```text
F:\Xinlindeyu\xin-gamemate\out\build\windows-x64\app\Release\XinGameMate.exe
```

CLion 中重载 CMake，沿用 `windows-x64` 预设和原有 `gamemate_runtime` 运行目标。先前 IDE 加载的是 `.deps/cef` 对应的标准运行库，而已验证媒体版在另一构建目录；现在默认预设、准备脚本与运行目录统一使用 `.deps/cef-media`。搜索框的原生微软拼音与 Ctrl+Space 切换也已接通；游戏进程需重新启动以加载新版覆盖组件。

此前的本地便携包 `out/packages/XinGameMate-0.5.1-alpha-media-windows-x64.zip` 是媒体修复阶段产物，不含后续输入法修复；本次新版以上述默认构建目录为准。以下体积为该便携包及媒体 SDK 的原测量值：

2026-10-29：默认运行目录的本地 H.264 1280×720 画面实际解码，AAC 解出非零 PCM；B 站公开样本正常播放、暂停、跳转及恢复。B 站为该样本选择 AV1 画面和 AAC 声音，H.264 由本地样本单独验证。6 个原生套件通过；65 项浏览器／自建 DX11 链路检查零跳过通过，包含微软拼音的原生组合、候选窗口、Ctrl+Space 切换及游戏输入上下文恢复。

| 产物 | 未压缩文件大小 | ZIP 大小 | 用途 |
| --- | ---: | ---: | --- |
| 应用运行目录，249 文件 | 458,834,286 bytes（458.83 MB） | 194,443,552 bytes（194.44 MB） | 本地便携测试，不含源码、PDB 或开发工具 |
| 完整媒体 SDK，974 文件 | 464,913,068 bytes（464.91 MB） | 195,855,519 bytes（195.86 MB） | 开发机复用，含头文件、wrapper、链接库、运行资源及构建／验收记录 |

这里的 MB 按 1,000,000 bytes 计算。ZIP 条目清单已与各自目录核对；正式安装器与对外分发授权仍在发布阶段处理。

## 换开发电脑，直接复用 SDK

完整 SDK 已备份到：

```text
F:\Xinlindeyu\xin-gamemate\.deps\cef-media-sdk-152.0.14-windows64-validated-20261029.zip
```

此 ZIP 不在 Git 中。新机器 clone 后，另将它复制到仓库的 `.deps/`，不需要携带 Chromium 源码或数百 GB 编译目录。仍需准备普通应用开发所用的 VS2022、Windows SDK、CMake、Node.js、`ui/node_modules` 及 `.deps/minhook`；以下步骤仅使用已准备的本地依赖，不自动下载。

在仓库根目录的 PowerShell 7 执行：

```powershell
./scripts/prepare-cef.ps1
cmake --preset windows-x64 -DFETCHCONTENT_FULLY_DISCONNECTED=ON "-DPOWERSHELL_EXECUTABLE=$(Join-Path $PSHOME 'pwsh.exe')" &&
cmake --build --preset windows-x64 --parallel 1 -- /nodeReuse:false
```

准备脚本会校验并复用已有媒体 SDK；缺少目录时从本地归档导入，不覆盖已有目录、不自动下载。也可通过 `CEF_ROOT` 显式指向本机构建机的完整 SDK，不必再解压一份。

工程沿用现有 `CEF_ROOT` 扩展点，原 `.deps/cef` 和标准运行版本保留；标准包对照需显式准备及选择，不再作为默认回退。预设使用 CEF 提供的 `/Z7` 选项，将编译调试信息放入 OBJ。`build.ps1` 传入当前 PowerShell 7 的真实路径，CMake 也会解析所选可执行文件，避免将 WindowsApps 执行别名直接用于运行文件收集。运行目录同时收集 `Chromium-CREDITS.html` 等许可证文件。

## 只有重新构建内核时，才使用源码工作区

修改或升级 CEF 内核、媒体配置时，才需要下面的构建机流程。当前源码与依赖已准备好，不再运行下载脚本，也不清空编译目录。在**普通 PowerShell 7** 中复用 `G:\cef-media`；不要同时启动两份构建。

## 先检查，再直接续编

```powershell
& 'F:\Xinlindeyu\xin-gamemate\scripts\build-cef-media.ps1' -Stage Check
```

`Check` 只读取固定版本、工具、配置和产物状态，不配置、不编译、不写日志。当前固定 CEF 为 `152.0.14+g8a0b5b9+chromium-152.0.7977.167`，源码提交及 VS／SDK 都需匹配已准备的本机环境。

若 `ConfigurationReady` 为 `true`，直接续编：

```powershell
& 'F:\Xinlindeyu\xin-gamemate\scripts\build-cef-media.ps1' -Stage Build -Jobs 4
```

Ninja 在当前终端前台运行，实时输出同时写入 `G:\cef-media\logs\media-build-*.log`。阶段状态、原生退出码和四项产物检查写入相邻的 `.ninja.json`；只有 `Status` 为 `Succeeded` 才表示这一阶段通过。退出码为零但缺少或留下空产物，同样失败。

中断时在这个终端按 Ctrl+C，等 Ninja 停止并返回 PowerShell 提示符，再关机。保留 `work\chromium\src\out\Release_GN_x64`，下次执行同一条 `-Stage Build`；有效输出由 Ninja 复用。续编使用原目录和普通用户环境，不需要清理源码或重置权限。

### 有失败项时，先完成其他独立任务

```powershell
& 'F:\Xinlindeyu\xin-gamemate\scripts\build-cef-media.ps1' -Stage Build -Jobs 4 -KeepGoing
```

`-KeepGoing` 使用本地 Ninja 的 `-k 0`，不因某项失败立刻停止，继续执行依赖仍然满足的任务。失败项及依赖它的任务仍不能完成；存在失败时 Ninja 最终仍返回非零，入口保留失败回执，不生成成功 SDK。不传该开关时，仍沿用遇错停止的原行为。

## 只有配置缺失或需要更新时，运行 Configure

```powershell
& 'F:\Xinlindeyu\xin-gamemate\scripts\build-cef-media.ps1' -Stage Configure
```

该阶段调用固定版本官方 `gclient_hook.py`，完成 CEF 翻译文件、补丁及 `Release_GN_x64` 工程生成；不编译。修改 CEF 源码、补丁或构建配置后，也先运行此阶段。

配置启用 H.264／AAC 所需的 `proprietary_codecs=true` 和 `ffmpeg_branding="Chrome"`，沿用 bootstrap、沙箱及离屏呈现。32 GB 本机使用 4 个编译任务、1 个链接任务，关闭 PGO／ThinLTO，`symbol_level=1`，不使用远程构建。全部环境变量只对本次脚本生效；入口不调用同步、更新或安装工具。

原来的 `-ConfigureOnly` 仍等价于 `-Stage Configure`。原来不传 `-Stage` 的 `-Jobs 4` 调用继续执行“配置后编译”；分阶段续编优先使用显式 `-Stage Build`，省去重复配置。

## 编译通过后，再生成完整 SDK

```powershell
& 'F:\Xinlindeyu\xin-gamemate\scripts\build-cef-media.ps1' -Stage Package
```

先检查媒体配置及 `libcef.dll`、`libcef.dll.lib`、`bootstrap.exe`、`bootstrapc.exe`，并要求最近一次 `Build` 回执为 `Succeeded` 且退出码为零。失败或仍在运行的继续编译不能借用旧成功回执提前打包。随后调用官方 `make_distrib.py` 生成 Windows x64 minimal SDK，不生成 Debug、PDB 分发包、文档或压缩包。

SDK 位置：

```text
G:\cef-media\sdk\cef_binary_152.0.14+g8a0b5b9+chromium-152.0.7977.167_windows64_media_minimal
```

官方脚本会覆盖同名输出，因此入口在目标已存在时停止并保留它。若打包失败留下了不完整目录，先查看该轮日志并处理失败，再明确处置这个 SDK 输出；不要清空 Chromium 编译目录。

入口验证 SDK 的头文件、wrapper、链接库、bootstrap、运行资源、版本和许可证文件后，才生成 `.gamemate-version`，并在 `.gamemate-media-build.json` 保存源码提交、GN 配置和时间。初次打包的播放状态为 `Pending`；本次完整 SDK 及备份中的记录已在实测后更新为 `Passed`，包含本地解码与 B 站控制测量值。

## 验收与证据

`scripts/verify-module02.ps1 -Suite browser -NativeIme -H264AacFixture <本地MP4路径>` 使用默认构建复现浏览器／覆盖链路、原生微软拼音和实际解码检查。媒体参数需指向已在本地的 Chromium `bear-1280x720.mp4`（H.264 high profile＋AAC）；不传新增参数时保留原检查入口。

`tests/probe-media.mjs <debug-port> <output-json> --play <graphics-test-exe>` 面向已启动的 `--gamemate-test` 隔离宿主；Profile 需用 `prepare-ui-fixture.mjs` 明确导入该自建图形程序。Windows 拒绝自动激活时，测试等待手动点击这个测试窗口，不跳过播放检查。原来的两个参数调用继续只诊断能力及网站初始化。

- 默认 IDE 构建、6 个原生套件、原生输入法 65 项链路及 B 站实际播放：`out/verification/ide-media-ime-20261029/`；输入法结果位于 `browser-native-ime-05/browser/results/`，网站结果位于 `bilibili-default-02/results/`。
- 最后的主界面回归按用户要求停止，不作为本轮通过证据。
- 此前独立媒体目录的应用构建与 6 个原生套件：`out/verification/cef-media-20261025/`。
- 60 项浏览器／原生链路、H.264 画面、AAC PCM、正常关闭：`out/verification/cef-media-20261029/browser-regression/`。当前实测 DPI 为 100%，无前台中断；下拉框先等已有淡入动画完成，再读取真实缓冲区，原白色阈值和点击命中条件不变，读回值为 `0xFFFFFF`。
- B 站实际播放、暂停、跳转、恢复及正常关闭：`out/verification/cef-media-20261029/bilibili-03/`。已查看页面播放截图及本地 H.264 解码帧。
- 原两参数探针兼容检查及标准版负对照：同目录 `standard-probe-compat/`。标准版仍返回 H.264／AAC MSE 不支持并显示 HTML5 错误，新媒体版返回支持并实际播放。
- ZIP 清单与大小：`out/verification/cef-media-20261029/artifacts.json`；便携 ZIP 实际解压启动：同目录 `portable/`。

SDK 及备份已可供普通开发机复用；客户只接收应用运行文件。真实游戏、独占全屏及保护环境仍按原适配范围实机验收。若用户决定回收构建空间，应保留 SDK、备份、版本／选项记录及分发所需源材料，再明确清理源码／中间产物；本轮未执行清理。

## 本轮检查

`tests/cef-media-workflow.ps1` 离线检查配置匹配、空／缺失产物、SDK 版本和完整性边界，以及前台原生命令的输出、退出码及工作目录恢复；不运行 Chromium，也不下载依赖。

```powershell
& 'F:\Xinlindeyu\xin-gamemate\tests\cef-media-workflow.ps1'
```

2026-10-25：本机 `Check` 及官方 `Configure` 通过，28 项离线流程检查通过；实际 `Package` 入口在核心产物缺失时拒绝打包，没有创建 SDK 目录，阶段结束后进程环境恢复。继续模式另以本地 Ninja 的两任务样本验证：一项失败后独立任务仍完成，最终退出码仍为 1。证据位于 `out/verification/cef-media-workflow-20261025/`。

11:57 从原工作区启动前台 `Build`，通过此前失败的 Rust `std`、`compiler_builtins` 及 Windows 依赖辅助步骤；13:37 推进到 13,904／58,438 项后，链接器写入 `vulkan-1.dll` 被拒绝，退出码 1。日志为 `G:\cef-media\logs\media-build-20261025-115717-332.log`，相邻 `.ninja.json` 记录阶段失败。用户随后要求继续处理，入口新增 `-KeepGoing` 以继续独立任务，不恢复拒绝访问／Procmon 排查。当时完整 SDK、项目接入及实际音视频验证等待后续编译产物。

14:02 用 `-Stage Build -Jobs 4 -KeepGoing` 续编，计数为 44,535，复用此前输出；18:03 后会话中断，最后到 22,057／44,535，日志没有 `FAILED`，原回执残留 `Running` 未正常收尾。日志为 `G:\cef-media\logs\media-build-20261025-140245-006.log`。

18:46 用户改在自己的普通 PowerShell 中续编剩余 22,478 项，23:36 全部完成，退出码 0，四项核心产物均存在；23:41 完整 SDK 打包通过。成功回执为 `G:\cef-media\logs\media-build-20261025-184637-363.log.ninja.json` 与 `media-package-20261025-234008-300.log.json`。此后应用完成独立构建，2026-10-29 的实际播放及回归结果见上节。
