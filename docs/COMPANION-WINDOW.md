# 伴侣窗口、操作模式与托盘设置

2026-10-23：模块 06 已完成开发及本机自查。沿用现有 Win32／CEF 宿主、原生覆盖通道、游戏识别服务及 SQLite 条目资料；实际游戏和多屏人工验收保留独立边界。

## 运行本轮实测修复版

先彻底退出旧宿主；如果游戏进程加载过旧版覆盖组件，请同时重启该游戏，再运行：

```text
out/build/windows-x64/app/Release/XinGameMate.exe
```

游戏先从主界面导入，再回到游戏唤出伴侣。展开时，伴侣内操作只给伴侣，点击窗口外的游戏区域立即归还键鼠；输入文字和跨边界拖动不同时触发游戏动作，鼠标捕获丢失也会释放手势。陪伴模式继续整窗穿透，原生覆盖失败时不激活桌面伴侣作为替代。

CLion 重载 CMake 后沿用 `windows-x64` 预设及 `gamemate_runtime` 目标；默认运行目录已切换到媒体 SDK，不必另找独立媒体构建。2026-10-30 已在真实 Muse Dash 中验证微软拼音从英文按 `Ctrl+Space` 切入中文、显示候选、鼠标选词、再次切换和输入交还。候选在游戏画面内绘制，按当前页最长词的实际字体宽度伸缩，不再依赖系统候选窗能否盖在游戏上。输入法上下文只在伴侣可编辑区域取得输入时启用，点击游戏区域后恢复游戏原上下文，包括游戏原本禁用输入法的情况。其他游戏、第三方输入法及真正独占全屏分别保留验证状态。

顶部“纠正游戏识别”在同一游戏内弹层完成；搜索页不再显示“关联当前游戏”复选框，但仍自动拼接游戏名。后退、前进、刷新位于来源选择左侧，切换到记录或 AI 后再回来保留搜索表单、同一个网页实例、导航历史、阅读位置和媒体进度，返回时视频保持暂停。伴侣窗口默认采用无边框竖屏手机比例（约 `9:16`），按目标游戏画面高度约 `73%` 自适应（16:9 屏约占 `23% 宽 × 73% 高`，最小可用保护 `360 × 480` DIP）并默认停靠在游戏画面右侧垂直居中（距右边缘约 `24` DIP），统一以目标游戏窗口所在显示器 DPI 为基准消除多屏 4K/2K 缩放错配；手动调整后的窗口按相对游戏画面比例（`window.settings` v3）归属各游戏条目保存与跨分辨率恢复，旧版 v1/v2 横屏配置升级时一次性重置为竖屏默认布局并保留原有透明度。操作模式下支持四边（`8` DIP）与四角（`12` DIP）不锁比例自由拖拽缩放（最小 `320 × 300` DIP，共享帧通道上限 `2560 × 2160` px），悬停边缘实时切换对应系统与自绘双向缩放光标，双击顶部拖动条可一键恢复默认竖屏位置与大小。网页默认采用桌面版（电脑端）视图与 `100%` 缩放（仍支持 `60%–150%` 手动微调与 `Ctrl + 滚轮`/`Ctrl + +/-/0`），搜索工具栏提供「桌面版 / 移动版」切换按钮（0 个标签页时同样可点击）并以`软件共享资料`持久保存全局视图偏好：用户手动切换后，关闭全部标签页、新建搜索、AI 来源跳转、切换游戏、退出游戏或重启软件均保持上次手切状态，多标签统一遵循该偏好（后台标签切换时自动同步，移动切回桌面自动将常见 `m.` 子域规范化回主域并刷新）；可信界面浮层在网页上方合成，命中检测采用相同层级；外网页面仍没有宿主桥。详见 [ADR 0016](adr/0016-portrait-proportional-companion-and-mobile-web-view.md) 与 [ADR 0018](adr/0018-default-desktop-web-view-and-sticky-preference.md)。

收起后的浮标中心与最小化按钮中心对齐，拖动浮标后沿用该锚点，靠边展开时作必要的防越界调整。主界面封面保持约 190–210 DIP，宽屏增加列数，窄屏继续适配。

### 媒体构建已接入并验证

本地构建与续编入口见[媒体 CEF 构建流程](CEF-MEDIA-BUILD.md)：检查、配置、前台编译、完整 SDK 打包及现有 `CEF_ROOT` 接入分别执行，复用已下载资料和有效产物。

2026-10-29：同一固定 CEF 152 的本地媒体构建已接入上述独立运行目录。本地 H.264 1280×720 画面与 AAC 非零 PCM 解码通过；B 站公开样本实际播放、暂停、跳转及恢复通过，不再显示 HTML5 不支持提示。该网站样本选择 AV1 画面＋AAC 声音，H.264 由本地样本单独验证。原生 6 套件与浏览器／自建 DX11 链路 60 项通过，浏览器零跳过。

早前标准包缺失 H.264／AAC 的诊断保留在 `out/verification/companion-fixes-media-final-02/result.json`：B 站初始化的 `video/mp4; codecs="avc1.42E01E,mp4a.40.2"` 与 `video/mp4; codecs="avc1.42001E, mp4a.40.2"` 分别返回 `false` 和空字符串。新构建这两项已返回支持。新播放证据见 `out/verification/cef-media-20261029/bilibili-03/`，解码及覆盖证据见同目录的 `browser-regression/`；诊断入口及 SDK 复用方式见[媒体 CEF 构建流程](CEF-MEDIA-BUILD.md)。

#### 百 GB 是开发构建空间，不是客户安装体积

2026-10-24 重新核对：[Chromium 的 Windows 源码构建要求](https://chromium.googlesource.com/chromium/src/+/main/docs/windows_build_instructions.md)列出至少 100 GB 空闲磁盘。这是源码、依赖、工具及编译输出的开发侧空间预算，不是固定下载量，也不是内存要求；具体 CEF 版本和构建配置的峰值占用还需评估。

针对本次媒体构建，更贴近的 [CEF 自动发行构建配置](https://chromiumembedded.github.io/cef/automated_build_setup.html#windows-configuration)列出至少 16 GB 内存、200 GB 空闲磁盘。本项目拟只构建 x64 Release，但尚未测得峰值，因此预算不按通用 Chromium 文档的 100 GB 下限安排。

客户只接收应用程序、CEF 运行库与资源、编译后的界面和许可证，不接收 Chromium 源码树、下载缓存、编译中间文件、Visual Studio、Windows SDK 或 Node.js，也不在客户机器上编译浏览器。该边界与现有 `gamemate_runtime` 目标及 [CEF 运行目录说明](https://chromiumembedded.github.io/cef/general_usage.html#application-layout)一致。

2026-10-24 的标准版 `out/build/companion-fixes/app/Release/` 有 255 个文件，合计 422,639,993 bytes，约 422.64 MB（403.06 MiB），没有 PDB 或 OBJ；其中包含少量旧界面资源。这是当时的标准运行目录参考。用户网页缓存位于独立资料目录，与开发构建空间分别计算。

2026-10-24 对上述标准目录进行 ZIP Deflate／SmallestSize 压缩测量，得到 183,909,405 bytes，约 183.91 MB（175.39 MiB）。2026-10-29 的新媒体运行目录为 249 文件、458,834,286 bytes（458.83 MB），便携 ZIP 为 194,443,552 bytes（194.44 MB）；已解压到中文带空格目录完成启动检查。它是本地便携测试包，不是 EXE／MSI 安装器；客户包不含源码、编译缓存或开发工具。

#### 已确认处理顺序：保留现有 CEF 链路，补齐媒体构建

1. 优先核验与当前完整版本匹配的 Windows x64 媒体构建，确认来源、构建配置、完整运行文件、更新路径与适用分发许可。目前没有已核验可直接集成的候选，不能将“下载任意 DLL 替换”视为可用方案。
2. 若没有合适的预编译包，再评估在开发机或专用构建机自行构建 CEF。H.264／AAC 的典型构建配置为 `proprietary_codecs=true ffmpeg_branding=Chrome`；它们是编译配置，不是给现有程序增加启动参数。开始大体积下载和编译前另行确认机器、空间与时间预算，发版前核实分发条件。
3. 取得构建后先验证 H.264 画面与 AAC 声音的实际解码，再验证实际 B 站视频、暂停与拖动进度，以及游戏前台、区域输入、收起／展开和切页保留。不能只检查能力接口返回值或错误提示是否消失。
4. 正式交付只收集所需运行文件，记录替换后的实际体积；独立 Windows 机器安装和运行检查仍随模块 12 的安装交付完成。

2026-10-24 用户确认按“先核验可信预编译包，找不到再评估自行编译”的顺序推进；自行编译前仍需报告并确认机器、磁盘和时间预算，尚未启动源码下载或编译。更换 WebView2 等内核会改变已验证的离屏呈现、输入和网页生命周期集成，本轮优先处理现有 CEF 的媒体依赖。其余修复可从上述运行入口先行实测。

#### 预编译来源核验：没有可直接替换的匹配候选

2026-10-24 已检查下列发行者自己的版本与构建资料，没有下载这些不匹配的大包：

| 来源 | 已核验事实 | 本轮处理 |
| --- | --- | --- |
| [GModPatchTool](https://github.com/solsticegamestudios/GModPatchTool/blob/master/README.md) | CEF 137.0.19／Chromium 137.0.7151.121；[Windows 构建脚本](https://github.com/solsticegamestudios/GModPatchTool/blob/master/cef_build/windows.bat)确有专有编解码选项，交付面向 Garry’s Mod | 与本项目 152 的完整版本和 bootstrap／沙箱发行方式不匹配，不复制其 DLL |
| [JetBrains/jcef](https://github.com/JetBrains/jcef/blob/dev/CMakeLists.txt) | 默认 CEF 150.0.14／Chromium 150.0.7871.129，交付属于 JCEF／JBR Java 集成；未取得该发行物启用 H.264＋AAC 的构建证据 | 不是本项目的原生 CEF 152 SDK，不直接混用 |
| [OBS](https://github.com/obsproject/obs-studio/blob/master/CMakePresets.json) | [33.0 版本](https://github.com/obsproject/obs-studio/releases/tag/33.0.0)的 CEF 是 150／7871，有 Windows x64 依赖，但未取得与本项目相同完整版本及媒体选项的证据 | 换用需要依赖迁移，不当作原地媒体替换 |
| Spotify 官方 CEF | 本地固定版本默认包的 H.264／AAC 能力检查失败，未核验到官方同版本的另一种媒体发行物 | 不根据未经证实的包名变体下载或替换 |

本轮保留现有完整版本，进入自编译预算评估，不为修复视频降级到上述旧内核。当前基线来自固定发行包 README：CEF `8a0b5b99fd4aac7e353f847685be05577298970c`、Chromium `dd78960ccd8a03a2fe1f629543d27783885b78e9`，发行日期 2026-10-17。后续媒体构建必须保留当前 `bootstrap.exe`／`RunWinMain`、沙箱和离屏呈现集成；既有 HTML5 能力探针只证明初始化缺项，实际画面与 AAC 声音仍须在新构建上验证。

#### 2026-10-24：本机自编译预算与准备记录

2026-10-24 环境核查与准备结果：

| 项目 | 当前情况 | 对下一步的影响 |
| --- | --- | --- |
| CPU／内存 | Ryzen 7 9700X，8 核 16 线程；约 31.15 GiB 物理内存（标称 32 GB） | 能承担构建，控制并行度，避免同时运行大型游戏负载 |
| F 盘 | NTFS、NVMe SSD，空闲约 219.3 GB | 贴近 CEF 自动构建参考值，不建议在现有项目盘直接开始 |
| G 盘 | NTFS、NVMe SSD，准备前空闲约 582.37 GB | 用户已批准 `G:\cef-media` 独立工作区，按约 300 GB 开发空间预算安排 |
| VS／SDK | Build Tools 2022 17.14.42、MSVC 14.44；SDK 工具实际版本 10.0.26100.9457 | 满足 [7977 分支列出的版本条件](https://chromiumembedded.github.io/cef/branches_and_building.html)，不因最新 main 的要求升级整套工具链 |
| ATL／MFC | 已按用户授权通过 VS 官方安装器补装，退出码 0；组件查询匹配，`atlmfc` 的 include／lib／src 已存在 | 此项不再缺失，无需重复下载或安装 |
| 构建辅助工具 | 已有 Ninja 1.12.1、CMake 3.31.6、Git 2.56.0；用户提供的 depot_tools、Python 3.11.8 和 CIPD 2.9.2 已完成本地配置 | 源码与子依赖同步交由用户运行，不执行会联网的引导脚本 |

300 GB 是建议预留量，不是已测峰值。首次冷构建按连续数小时至一天以上的资源窗口安排，实际下载和编译时耗在执行后记录。建议固定现有 CEF commit 与其[明确指定的 Chromium tag](https://raw.githubusercontent.com/chromiumembedded/cef/8a0b5b9/CHROMIUM_BUILD_COMPATIBILITY.txt)，只做 Windows x64、Release、非 component 媒体构建，并由固定版本的官方分发脚本生成完整最小 SDK；不生成不需要的 Debug 版本或分发调试符号。

2026-10-24 用户已授权在 `G:\cef-media` 使用独立工作区及约 300 GB 开发空间预算，并补装 ATL／MFC。工作区已创建，固定 CEF 提交的官方 `automate-git.py` 已保存至 `G:\cef-media\tools\automate-git.py`；depot_tools 的 Git 下载因源站连接失败结束，Chromium 尚未同步，媒体内核尚未开始编译。新运行文件验证通过前，保留项目当前官方 CEF 与可运行版本；媒体分发许可随正式对外发布继续核实。

用户随后明确改为自行完成所有下载：助手只核对官方链接及文件元数据、给出保存位置，不代为下载，也不执行会自动下载依赖的 Git／gclient／构建步骤。ATL／MFC 已进入安装后的本地收尾阶段，未强制终止安装，最终正常退出；后续不再发起新的联网安装。

用户已下载 [官方 depot_tools.zip](https://storage.googleapis.com/chrome-infra/depot_tools.zip)，保存至 `G:\cef-media\downloads\depot_tools.zip`，大小 31,552,284 bytes（约 31.55 MB）。2026-10-24 本地解压至 `G:\cef-media\depot_tools`，使用包内已有 Git 历史选择 CEF 发行日期的提交 `d38909eb68d85b91259f4bf20fe5ebcd38461bc2`，并用官方支持的 `.disable_auto_update` 标记禁用自动更新。

固定版本的引导清单要求 CPython `2@3.11.8.chromium.35`，CIPD 客户端版本为 `git_revision:7a04966073ee0fee4501e766b6200e98faae91b1`。Chromium 主源码及按固定版本 DEPS 指定的子依赖仍需后续同步，不能把这个工具包当作完整离线编译环境；同步由用户自行执行。

以下两个文件已由用户下载：

| 官方链接 | 本地保存位置 |
| --- | --- |
| [固定版本 Windows x64 CIPD 客户端](https://chrome-infra-packages.appspot.com/client?platform=windows-amd64&version=git_revision:7a04966073ee0fee4501e766b6200e98faae91b1) | `G:\cef-media\downloads\cipd.exe` |
| [固定版本 CPython 运行时](https://chrome-infra-packages.appspot.com/dl/infra/3pp/tools/cpython3/windows-amd64/+/version:2@3.11.8.chromium.35) | `G:\cef-media\downloads\cpython3-windows-amd64.zip` |

已核对 CIPD 客户端与固定工具包内的发布方摘要一致。Python 包已解压至 `G:\cef-media\depot_tools\bootstrap-2@3_11_8_chromium_35_bin\python3\`，含 `bin\python3.exe`；CIPD 原始 EXE 已放在 `G:\cef-media\depot_tools\.cipd_client.exe`。官方 `bootstrap/bootstrap.py` 在隔离 Git 配置下完成本地入口生成，`python3.bat --version` 返回 Python 3.11.8、原始 CIPD 的 `version` 返回 2.9.2，固定自动化脚本的 `--help` 可运行。没有执行 `cipd.bat`、`win_tools.bat`、CIPD ensure／selfupdate 或任何下载阶段。

这两个文件仍不包含 vpython、Chromium 或 DEPS 全套依赖。完成本地引导配置后，由用户本人运行固定官方 `automate-git.py` 的源码准备入口，使用 `--branch=7977 --checkout=8a0b5b99fd4aac7e353f847685be05577298970c --no-depot-tools-update --no-chromium-history --x64-build --no-build --no-distrib`。这会下载主源码、子仓库和工具并执行 hooks，不能由助手代跑；`--no-build` 仅禁止 CEF 编译，不代表离线。源码 ZIP 缺少所需 Git 元数据，不能用来替代完整 checkout 和依赖同步。

初次准备源码时，由用户在项目根目录的 PowerShell 7 手动运行：

```powershell
./scripts/download-cef-media-sources.ps1
```

该入口调用已经准备的官方自动化脚本，源码工作区为 `G:\cef-media\work`，输出同时显示在终端并写入 `G:\cef-media\logs\source-download-*.log`。它不切换项目的现有 CEF、不编译、不生成分发包，也不写入全局 PATH。若中途报错，保留现场和日志，按具体错误继续处理，不添加 `--force-clean` 重新下载整棵源码。此入口已通过 PowerShell 语法检查；真实网络同步需由用户运行后确认结果。

#### 同步停在 gclient 时，先检查可见的 CIPD 准备阶段

2026-10-24 用户手动重试后，CEF checkout 已到固定提交，但 Chromium `src` 尚未生成。当前进程树停在 `.cipd_client.exe selfupdate`，不是正在编译，也尚未进入大体积 Chromium 源码传输；官方 `vpython3.bat` 把工具初始化输出重定向到空设备，因此终端只留下 `gclient sync` 一行。

本机 Windows 已启用 `127.0.0.1:7890` HTTP 代理，端口正在监听；诊断进程未配置 `HTTPS_PROXY`。命令行工具不能假定沿用浏览器的系统代理，所以下次由用户显式给下载进程传入现有代理：

```powershell
./scripts/download-cef-media-sources.ps1 -ProxyUrl 'http://127.0.0.1:7890'
```

先在旧终端按 Ctrl+C，返回提示符后再运行，避免两份同步竞争同一工作区。脚本仅在本次调用中设置 HTTP／HTTPS 代理和普通文本进度，退出时恢复原值，不修改 Windows 或全局环境。未传代理参数时保留原命令行网络配置。

入口现已将固定 CIPD selfupdate、官方 Python 包 ensure、gclient／vpython 工具 ensure 显示为前三个独立阶段，各阶段的正常输出和错误写入同一日志，全部成功后才进入源码同步。各阶段继续使用官方版本文件、摘要与 ensure 清单，由 CIPD 记录包安装状态。已用离线 `version` 和无效命令检查日志及退出码传播；联网恢复尚需用户运行验证。

#### 代理恢复后：Python 包已下载，CIPD 本地安装仍被拒绝

2026-10-24 15:40 用户带代理运行后，固定 CIPD 客户端初始化通过，19.7 MB Python 包在约 6 秒内取回。失败转为解压暂存文件时的 `Access is denied`，主要涉及 `ucrtbase.dll`、`vcruntime140.dll` 和 `api-ms-win-*` 等 42 个运行库文件，源码同步阶段尚未开始。日志见 `G:\cef-media\logs\source-download-20261024-154016.log`。

离线检查确认用户保存的原始包实例为 `infra/3pp/tools/cpython3/windows-amd64:EfwGjXJshOrpv0PsG7VqQ1_r2tusJOaoCg2LjarBnVAC`，与 ensure 目标一致。目录 ACL 允许当前用户修改，当前没有 Python／CIPD 进程占用；通过官方 `pkg-deploy` 在全新诊断目录仍能复现，单线程结果相同。普通文件创建测试可以写入同类文件名；仅四个本地文件的 CIPD 测试包中，即使 `ucrtbase.dll` 内容只是文本，仍在该文件名处被拒绝，实际 DLL 内容使用其他文件名则未报同类错误。

当时证据将问题缩小到 CIPD 创建特定运行库文件名时的本机交互，Windows Defender 与应用事件中未取得对应记录。用户随后报告手动调整过安全软件，该安装阶段通过，主源码与子依赖同步继续推进；具体调整内容尚未记录，不能将这一处经过视为已完成的通用环境修复。

诊断输出保留在 `G:\cef-media\diagnostics\python-package-*.log`、`python-package-*-result.json` 和本地文件 I/O 测试目录。助手未修改 Windows 权限或防护设置。

#### 16:20 曾停在 runhooks：Python 依赖中的 MFC DLL 写入被拒绝

2026-10-24 16:20 的一次日志显示，`gclient sync` 已返回并进入 `gclient runhooks`。其 `src/.vpython3` 环境安装在 `pythonwin/mfc140u.dll` 处遇到 `Permission denied`，导致 hook 及自动化脚本失败，终端已返回提示符。失败文件位于 `C:\Users\Xinlindeyu\AppData\Local\vpython-root.0\store\python_venv-qfv0pg3bflai47oak20daostvs\contents\Lib\site-packages\pythonwin\`；检查时 DLL 不存在，目录 ACL 允许当前用户完整访问，也没有相关 Python 进程存活。

主源码和已经同步的依赖继续保留。该轮先核对本机防护对 `pip-3.11.exe`／Python 的文件写入限制，保留共享缓存。用户后来完成了续跑，结果见下文；不能把某台机器上的防护调整当作其他开发机的固定前提。

#### 源码准备与首次媒体编译记录

2026-10-24 17:47 与 17:55 的两次用户手动续跑均正常结束，屏幕显示 `Source and dependency preparation completed`。官方准备补丁、gclient 依赖同步和 hooks 均通过；固定版本的 `src/cef`、GN 与 Clang 已到位。证据为 `G:\cef-media\logs\source-download-20261024-174719.log` 与 `source-download-20261024-175532.log`，不必继续重复运行下载入口。

本地媒体编译入口为 `scripts/build-cef-media.ps1`，沿用官方 CEF `gclient_hook.py` 生成翻译文件、应用补丁和生成 Ninja 工程。只配置 `Release_GN_x64`，启用 `proprietary_codecs=true ffmpeg_branding=Chrome`，目标为 `libcef bootstrap bootstrapc`；默认 4 个并行任务、1 个链接任务。为适应 32 GB 内存和现有离线资料，本轮使用 `chrome_pgo_phase=0 use_thin_lto=false symbol_level=1`，不采用 PGO／ThinLTO 优化；后续性能与体积以该构建实测，不当作 Spotify 标准发行物的等价性能结论。执行使用本地 Ninja，关闭远程构建并禁止 CIPD 联网。

配置发现 F 盘 VS2022 和 G 盘 SDK 不在 Chromium 默认搜索路径，入口现通过 vswhere 和 SDK 注册表发现，并仅在本进程设置官方支持的路径变量。随后生成曾报缺少 `G:\Windows Kits\10\Debuggers\x64\dbghelp.dll`，失败证据：`G:\cef-media\logs\media-build-20261024-183032.log`。用户已通过现有 SDK 维护入口补装 **Debugging Tools for Windows**，`dbghelp.dll`、`dbgcore.dll` 和 `symsrv.dll` 均为 10.0.26100.9457。

该次维护由用户操作，保留已有组件，仅新增 **Debugging Tools for Windows**，安装目录沿用 G 盘 SDK；[微软组件说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/debugger-download-tools)确认可通过 SDK 安装器选择该功能。组件已验证，不需再次安装或重下源码。

2026-10-24 19:39 已由 `scripts/build-cef-media.ps1 -Jobs 4` 启动本地媒体构建，官方配置和唯一 Release Ninja 工程生成通过，随后进入约 59,386 个构建动作的实际 C++／Rust 编译。日志：`G:\cef-media\logs\media-build-20261024-193948.log`；外层输出：`G:\cef-media\logs\media-build-launch.log`。构建完成后仍需生成完整 minimal SDK、接入宿主并验证 H.264／AAC 实际播放，当前还没有把新内核当作可交付媒体修复。

该轮构建在约 482 个动作后提前退出，最初入口只检查退出码而误报了完成；`libcef.dll` 和 bootstrap 产物实际缺失，因此该回执不计为成功。入口已改为显式记录 Ninja 原生 PID、起止时间、退出码和四项目标产物状态，分别保留 stdout／stderr，使用与官方分发一致的 `libcef.dll.lib` 原始导入库名称。

20:24 用户手动退出安全软件后要求续编，这次明确返回退出码 1：Python 在启动刚生成的 Rust `compiler_builtins_compiler_builtins_vunknown_build_script.exe` 时被 Windows 返回 `WinError 5`。文件为有效 EXE 且仍在；当时 ACL 禁用了父目录继承，仅 Everyone 读取及 Administrators 完整权限，普通用户构建进程没有执行权限。记录见 `G:\cef-media\logs\media-build-20261024-202436.log.ninja.json` 及对应 stdout。

用户明确同意单文件修复后，2026-10-24 22:01 经用户确认 UAC，只对该辅助 EXE 恢复父目录权限继承。原权限备份为 `G:\cef-media\logs\rust-helper-acl-20261024-215528.json`，成功回执为 `rust-helper-acl-repair-result.json`。随后读取到的访问规则已包含普通用户的读写执行权限；继承标志后来再次显示为受保护，但不能据这个标志认定执行权又丢失，不再反复改 ACL。

修复后自动构建仍存在提前退出或辅助程序启动拒绝。22:24 以普通用户启动的独立 PowerShell 构建也在 Rust 辅助程序处返回 `WinError 5`，没有生成核心 DLL。Ninja 只读演练确认当时仍有约 58,898 项待完成工作，不能将退出码 0 当作完成。

23:08 用户在普通 PowerShell 7 启动同一入口，日志为 `G:\cef-media\logs\media-build-20261024-230800.log`。此前修复的 `compiler_builtins` 辅助程序及后续 Rust 编译通过，但本轮在 458／58,893 项时停止，23:12 退出码为 1：新生成的 `win_clang_x64_for_rust_host_build_tools/std_std_vunknown_build_script.exe` 启动时返回 `WinError 5`。该文件 23:11:41 生成，正常继承父目录权限，Users 有读执行权限、Authenticated Users 有修改权限，不能再将拒绝归因于缺少文件执行权限。普通用户终端也出现该错误，不能将问题限定为助手的自动执行环境。

对应时间的 Code Integrity、AppLocker 与 Defender 日志没有匹配记录；23:22 使用 Windows Restart Manager 查询该辅助 EXE，没有发现当时持续占用该文件的进程，这不排除失败发生时的短暂占用。此轮已结束，核心 DLL 与 bootstrap 均未生成。2026-10-25 用户停止拒绝访问及 Procmon 排查，确认保留现有源码、依赖和输出，改为重整本地构建流程；执行失败保留为未解决项，不再安排权限修改或跟踪抓取。

构建中断后保留 `src/out/Release_GN_x64`，再次运行同一构建入口可由 Ninja 复用有效输出；不要同时启动两份。需要中止用户终端中的构建时，在该终端按 Ctrl+C 并等待返回提示符，再关机。现有项目使用的标准 CEF 和可运行程序仍保留。

确认没有另一份构建运行后，在普通 PowerShell 7 的项目根目录启动或续接：

```powershell
./scripts/build-cef-media.ps1 -Jobs 4
```

重整后的入口以 `-Stage Check` 只读检查，`-Stage Configure` 单独生成配置，`-Stage Build` 在当前终端前台续编，`-Stage Package` 调用官方脚本生成完整 SDK；不再使用隐藏后台进程和轮询输出。日志和阶段回执同时保留，编译通过还要求四项产物非空。原来的 `-Jobs 4` 调用仍先配置再编译，`-ConfigureOnly` 保留。内核已于 2026-10-25 编译及打包完成，实际音视频验证于 2026-10-29 通过；完整命令、成功回执和 SDK 接入见[媒体 CEF 构建流程](CEF-MEDIA-BUILD.md)。

#### 中断或关机后，从已下载的工作区继续

正在同步时，先在所属终端按 Ctrl+C，等待回到 PowerShell 提示符，再正常关机。保留 `G:\cef-media` 及已存在的 vpython 资料；已经完成的仓库和包可复用，正在传输的某个仓库／包可能需要重传，不承诺逐字节续传。编译阶段则保留 Ninja 输出，按上节的构建入口继续。

恢复网络及上述文件写入条件后，由用户在项目根目录运行：

```powershell
./scripts/download-cef-media-sources.ps1 -Resume -ProxyUrl 'http://127.0.0.1:7890'
```

`-Resume` 先验证当前 CEF 提交及 Chromium 版本，再显式运行官方 gclient 补齐依赖、应用官方准备补丁并完成 hooks，最后让原自动化入口完成 CEF 源码布置。这样避免固定版本的 no-history 逻辑因 `src` 已存在而跳过尚未完成的同步；不添加清理／重置参数。初次主仓库尚不完整时会保留现场并报错，不自动删除重下。续跑入口已通过离线的版本检查、调用顺序和错误版本保留测试，实际联网续跑仍由用户启动。

#### 换开发电脑时复用 SDK，不重复编译内核

普通开发机 clone 本项目后，只需取得同一份固定版本的媒体 CEF 二进制 SDK，再通过现有 CMake／前端入口编译伴侣；不需要 Chromium 源码树及数百 GB 的内核构建工作区。修改或升级 CEF 内核、媒体配置时，再由构建机产生新的 SDK 供开发机复用。

完整媒体 SDK 已产出并备份为 `.deps/cef-media-sdk-152.0.14-windows64-validated-20261029.zip`，含 974 个文件，已核对归档条目及通过状态记录。ZIP 不在 Git 中，新开发机需另带该备份；项目默认准备脚本仍指向标准 CEF，媒体应用使用现有 `CEF_ROOT` 显式接入。对外托管与媒体分发授权留在发布阶段处理。

#### 验证并备份 SDK 后，可以回收内核构建空间

媒体构建产出完整 SDK、实际音视频及伴侣回归通过，并将 SDK 放在独立保留位置及备份后，可以删除专用工作区中的 Chromium／CEF 源码树、下载缓存和编译中间产物。清理范围不包含项目使用的媒体 SDK、可复用 SDK 压缩包、版本及构建选项记录、必要补丁和许可证／分发所需源材料；运行 DLL 不是完整开发 SDK，头文件、链接库和 C++ wrapper 源码也需保留。

这样回收空间不影响继续构建伴侣或客户运行，但会失去 Chromium 增量构建缓存；以后修改内核、媒体配置或升级内核，需要重新取得源码依赖并完整编译。SDK 备份和本地便携测试包现已生成，本轮没有删除源码或既有资料。

## 已确认的行为

- 两组软件级快捷键默认是 `Ctrl+Alt+0`（唤出／收起）和 `Ctrl+Alt+M`（操作／陪伴）。主界面设置可修改；只有系统注册及保存成功才显示为生效。冲突时拒绝新组合并保留旧组合，两个动作不能使用同一组合。
- 每次展开均进入操作模式；首次与后续页面继续由本次游玩管理。收起或隐藏时模式键不展开窗口，唤出键可以恢复隐藏的伴侣。陪伴模式保持内容可见并将输入交还游戏，透明度与点击穿透分别管理。
- 操作模式按伴侣矩形和当前手势归属分配输入，窗口外仍可操作游戏。键盘、轮询键态与 Raw Input 使用一致归属；文字输入只作用于伴侣，拖动保持起点归属，捕获丢失会取消手势。
- 伴侣窗口移除 Windows 标题栏，顶部空白可拖动，边缘可缩放；右上角继续只有模式和最小化。底部左侧常驻透明度滑块和百分比，调整即保存；快捷键提示位于右侧并靠右对齐，不再增加设置按钮或弹窗。默认完全不透明，最低保留 30% 可见度。浮标约 44 DIP，可点击展开、拖动及隐藏。
- 主界面、伴侣、浮标和关联窗在窗口样式上移除系统标题栏，统一处理客户区计算和非客户区激活／重绘，点击浮标也不会出现系统标题栏。原生故障提示和文件选择器在其模态调用期间使用当前线程的局部窗口钩子移除标题栏，不替换原生的选择、校验与取消流程。
- 悬浮入口和伴侣窗口仅在实际游戏中显示。普通窗口承载与原生覆盖分别保存位置、大小，透明度共用，原有设置保留；切到桌面不展示普通窗口伴侣。窗口与浮标在显示器、工作区、DPI 或游戏画面尺寸变化后保持在可操作区域；不同条目的设置互不混用。
- 实际游戏进入前台后仅显示悬浮入口，点击入口或按唤出快捷键才展开伴侣，不打开主界面，也不消耗尚未手动唤出的首次页面状态。“打开游戏”只提交启动请求。
- Alt+Tab 离开游戏时临时隐藏入口和伴侣并暂停媒体；切回恢复原收起／展开状态、页面与操作模式，视频仍需手动继续。手动隐藏保持隐藏，游戏退出后不留下桌面入口。
- 托盘提供打开主界面、恢复伴侣、恢复悬浮入口、隐藏伴侣及彻底退出。恢复伴侣或入口只针对仍在运行的实际游戏，并先返回游戏；没有当前游戏时不展开伴侣或回退打开主界面。托盘不可用时保留主界面作为软件恢复入口。
- 主界面关闭三态偏好沿用既有实现：默认询问、可记住隐藏或退出、取消不改变偏好、设置可恢复询问。托盘退出始终彻底退出。
- “记录／搜索／AI”导航在本模块接通；记录编辑与 AI 问答分别由 07／11 接入，当前页面不伪造记录或回答。

## 验收

1. 两组快捷键可修改、重启恢复，冲突或保存失败不使原组合失效。
2. 在自建游戏目标中验证操作、陪伴、收起、隐藏与恢复，检查输入归属、浮标点击和拖动；桌面启动无入口，切出隐藏、切回恢复，游戏退出后无桌面入口。
3. 两个游戏条目的桌面／游戏内窗口设置与透明度独立保存，软件重开、条目切换和工作区变化后恢复正确；删除后不接受迟到写入。
4. 首次记录、同次后续页面恢复、软件重开重新首次、游戏退出收起以及完整关闭生命周期通过现有宿主入口验证。

构建、策略、真实 CEF 宿主、自建图形目标和人工验收分别记录。自建目标不能证明实际游戏、真正独占全屏、正常保护环境或实际视频网站通过。

## 实现边界与依据

窗口设置保存在统一条目资料的原生保留键 `window.settings`；通用界面资料接口不能覆盖该键。透明度保存请求携带原条目 ID，切换游戏后拒绝旧请求。桌面位置使用工作区坐标，游戏内位置使用目标客户区坐标，分别记录尺寸及 DPI，收起不会把 44 DIP 写成内容窗口尺寸。DXGI 缓冲区与客户区尺寸不同时，内容、裁切和光标采用同一比例映射，输入仍使用客户区坐标。数据库保存失败时保留当前调整并提示重试；透明度及快捷键在保存失败后恢复原值或原注册。

普通 Win32 分层窗口及既有桌面位置字段继续保留用于资料兼容和显式隔离夹具，正式运行不自动降级为可激活桌面伴侣。游戏覆盖沿用原有 DX11／DX12 通道，透明度在像素着色器混合时应用，原有图形状态保存与恢复继续生效。位置、缩放及浮标手势沿用有界输入通道。

2026-10-23 实施前复核的官方资料：[全局快捷键注册与冲突](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerhotkey)、[分层窗口和输入穿透](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features)、[窗口透明度](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setlayeredwindowattributes)、[显示器定位](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-monitorfromrect)、[DPI 变化建议矩形](https://learn.microsoft.com/en-us/windows/win32/hidpi/wm-dpichanged)、[Direct3D 常量缓冲区](https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-resources-buffers-constant-how-to)。CEF 拖动区域继续复用固定版本头文件 `include/cef_drag_handler.h` 的 `OnDraggableRegionsChanged` 扩展点。

前台展示门控复核了 [GetForegroundWindow](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getforegroundwindow)、[根窗口识别](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getancestor)和 [ShowWindow](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-showwindow)。原生覆盖在绘制与输入处校验目标前台；临时切出单独控制有效可见性，不改写收起和手动隐藏状态。

## 复现入口

```powershell
ctest --test-dir out/build/windows-x64 -C Release --output-on-failure
./scripts/verify-module06.ps1
./scripts/verify-module02.ps1 -Suite all
./scripts/verify-module05.ps1
```

三个宿主脚本均使用独立 Profile，检查正常退出、CEF 关闭完成及无残留子进程。可用 `-BuildDirectory` 指向已构建目录，使用 `-OutputDirectory` 指定新的证据目录。

## 本机验证结果

### 2026-10-30：真实游戏中文输入与自适应候选框

用户反馈：游戏内搜索框可以输入英文字母，但按其使用的 `Ctrl+Space` 后仍无法切入中文；所附状态截图停留在“英／拼”，期望为“中／拼”。用户随后指出只有拼音组合串、没有候选窗，也不能算修复，并要求候选框随词长自动伸缩，不保留固定宽度的大块空白。

本轮要求是通用的游戏内中文输入兼容，不按游戏名称硬编码，也不局限于微软拼音；搜狗等第三方 Windows 输入法纳入支持目标。继续保留游戏不切出、不最小化、独占全屏支持及不关闭或绕过保护机制的既定要求。

修复验收须从游戏原本的英文输入状态开始，不在测试准备阶段强制开启中文；检查 `Ctrl+Space` 首次切入、切回英文、再次切入中文，拼音组合、候选选择和中文上屏，以及点击游戏区域、收起和模式切换后的输入交还。微软拼音与第三方输入法、实际游戏与自建目标分别记录结果；仅托盘图标变化或合成消息通过不作为中文输入成功的证据。

调查与真实回归发现了三类问题。原 `UpdateIme()` 以创建过上下文代替实际关联验证，测试又预先开启中文；游戏调用的 IMM API 也不能通过钩本组件的导入跳板来拦截，现已使用真实导出地址并覆盖基础及 Ex 关联入口。进入文字输入时启用伴侣自己的输入服务，游戏原本禁用 IME 时先保留英文转换模式，不强制切成中文；`GetMessage` 与 `PeekMessage` 都保持 Windows／输入法可读取真实修饰键。

实际 Muse Dash 中剩余的失败发生在伴侣自己的原生候选定位／系统 caret 操作之后：每轮初始化都能短暂关联，随后立即失效，只有英文字符。自绘候选改为直接使用 CEF caret 坐标，不再创建或移动游戏的系统 caret，也不伪造窗口的 IME 焦点消息；原生定位仅保留给确实需要原生界面的输入法分支。修正后同一真实游戏的 `imeResetInUpdate` 和重新关联次数均为 0，中文组合与选词可持续工作。早期失败证据保留于 `out/verification/ime-20261030/musedash-private-endpoint/` 和 `musedash-native-context-lifecycle/`，不作为通过项。

2026-10-30 用户确认必要时由伴侣绘制候选，不要求复刻输入法皮肤。普通显示模式也出现了原生候选不可见的实际反例，因此可读取的候选统一进入现有 DX11／DX12 覆盖，不再仅按独占全屏开关。来源支持 TSF 候选通知及传统 IMM 列表，不强制把线程改为 UI-less 模式，不改变游戏 COM apartment。按 [Windows TSF UI-less 模式说明](https://learn.microsoft.com/en-us/windows/win32/tsf/uiless-mode-overview)，UI-less 线程只激活支持该模式的输入服务，单一 UI-less 路径会排除部分第三方输入法。决定见[游戏内候选承载](adr/0007-overlay-ime-candidates.md)。

候选宽度使用与实际绘制相同的字体，通过 [GetTextExtentPoint32W](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-gettextextentpoint32w) 测量当前页各行的完整编号及词语，取最长行加必要内边距。换词、翻页和 DPI 改变时重新计算；长词展开、短词收回，位置保持在游戏边界内。候选内容与鼠标命中使用同一快照及几何；后台画面不显示候选，关闭候选后移除实际像素。候选传输争用只重试快照，不把短暂争用误判为输入法不支持。

真实 Muse Dash（Unity 2019.4.41.16471359，DX11，`dxgiFullscreen=false`）与本机微软拼音 10.0.26100.9278 的 8 项输入检查通过，实际文本为 `abc仲文abc测试`；“仲文”来自鼠标选择第二个实际候选，并非字符串注入。短词页宽 83 px，候选和上屏截图已查看；点击游戏区域后 `imeActive=false`、候选关闭、游戏仍在前台。证据位于 `out/verification/ime-20261030/musedash-overlay-caret-owner/results/`。

自建 `GetMessage` 目标同时持续调用基础及 Ex API 禁用 IME，仍完成首次中文、鼠标选词、英文／中文切换、长短词伸缩及翻页。实测短词页 67 px、长词页 163 px，翻页后按当前页重新计算；实际最终文本为 `abc仲文abc测试中华人民共和国你`。候选、长词、短词及第二页截图位于 `out/verification/ime-20261030/cef-accepted-pages/browser/results/`。该次完整脚本在末段窗口缩放检查失败：几何为 676×504，通道最后画面停在中间帧 671×501；不能将整套脚本记为通过。通道原来忽略有界画面发布的争用结果，现已补齐下一轮宿主轮询重新发布最新自有画面的路径，不缓存 CEF 临时缓冲区，不改变原有帧回调入口。

解锁后已用当前构建完成剩余验收：`cef-unlocked-final` 的 67 项浏览器／原生链路检查零跳过通过，并正常关闭、无残留子进程；末段画面从中间帧收敛为正确的 676×504，和窗口几何一致。短词 67 px、长词 163 px、翻页后 67 px，键盘翻页、鼠标选词、关闭候选和输入交还均通过。`native_overlay` 的 DX11／DX12 原生图形套件通过；`native_overlay_protocol` 的 16 项无桌面协议／字宽检查通过。完整证据分别位于 `out/verification/ime-20261030/cef-unlocked-final/browser/results/` 和 `out/build/windows-x64/Testing/Temporary/LastTest.log`。此前因 `LockApp` 锁屏而超时的 `cef-accepted-frame-retry` 继续保留为未通过记录，不覆盖为成功。

当前构建也重新完成真实 Muse Dash 的 8 项输入检查，文本为 `abc仲文abc测试`；候选页宽 83 px，`imeReassociations=0`、`imeResetInUpdate=0`，输入交还后候选关闭且游戏保持前台。最新真实游戏证据位于 `out/verification/ime-20261030/musedash-unlocked-final/results/`，候选与上屏画面已查看。该游戏本次为 DX11、非 DXGI 独占全屏；不据此宣称其他游戏或真正独占全屏已经通过。

可复现入口：`scripts/verify-module02.ps1 -Suite browser -NativeImeReset -NativeImeGetMessage` 覆盖自建目标；真实游戏先正常启动，再运行 `scripts/verify-game-ime.ps1 -GameProcessId <实际 PID> -GameExecutable <实际绝对路径>`，只操作隔离伴侣资料里的搜索框，校验目标 PID 与程序路径，不进行游戏操作。真实游戏脚本不预先设置中文或打开游戏原输入法，输入由物理扫描码进入正常 Windows 链路。

本机只有已启用的微软拼音；用户明确选择不安装搜狗，先完成现有环境修复。第三方输入法的实际验证保留为未验证，不以微软拼音结果替代。

### 2026-10-29：默认 IDE 入口与原生中文输入法

默认 `out/build/windows-x64` 已重新构建，实际加载同目录的媒体 `libcef.dll`（305,996,288 bytes）。本地 H.264 画面、AAC PCM 与 B 站实际播放、暂停、跳转和恢复均通过；B 站此次为 483 帧，AAC 解码字节非零。

微软拼音在自建 DX11 目标中使用真实键盘输入得到“中文abc测试”，Ctrl+Space 切到英文再切回中文；候选窗口已查看，目标保持前台，点击目标后恢复原先为空的输入法上下文及键盘输入。测试入口在准备阶段预先开启中文，因此没有覆盖从游戏原本的英文状态首次启用中文。65 项浏览器／自建 DX11 链路零跳过，6 个原生套件通过。证据位于 `out/verification/ide-media-ime-20261029/`。最后的主界面回归按用户要求停止，不作为通过项；正式游戏与第三方输入法尚未验收。

### 2026-10-29：媒体 SDK、实际视频及回归

媒体版应用位于 `out/build/cef-media/app/Release/`，完整 CMake／MSBuild 构建通过，原生 6 个套件通过。沿用同一固定 CEF 版本、bootstrap／沙箱、离屏网页与原生覆盖通道，原标准 SDK 和运行版本保留。

- 60 项浏览器／原生链路，零跳过：含原输入归属、游戏前台、识别纠正、搜索状态、浮标锚点、菜单层级／命中、90% 网页缩放、媒体暂停恢复，以及新增的 H.264／AAC 实际解码。本轮为 100% DPI，无前台中断。菜单检查先等待已有淡入动画结束，再按原白色阈值读取真实缓冲区，结果 `0xFFFFFF`；未更改合成代码。
- 本地 `bear-1280x720.mp4`：H.264 解码帧已查看，AAC 输出双声道 48 kHz 的非零 PCM；完整测量保留在 `browser-smoke.json`。
- B 站 `BV1hd4y1G7Xj`：实际播放、暂停、跳转、恢复通过，482 个视频帧，音频解码字节非零，无 HTML5 错误；样本使用 AV1＋AAC，已查看播放器实图。
- 本地 ZIP：249 文件清单匹配，在中文带空格临时目录、不同工作目录中完成真实启动、界面资源、H.264／AAC 能力及正常关闭检查；完整 SDK 的 974 文件备份清单匹配。

证据见 `out/verification/cef-media-20261025/` 和 `out/verification/cef-media-20261029/`。本轮未操作正式游戏或用户资料；真实游戏、独占全屏及保护环境继续按原适配范围实机验收。

### 2026-10-24：本轮实测问题修复

修复版完整构建通过。以下检查分别使用隔离资料，复用同一候选版本仍适用的证据：

- 游戏库 123 项：最大化时封面宽度不超过 210 DIP，宽屏增加列数，窄屏和导入流程保持可用。证据：`out/verification/companion-fixes-final-02/host/results/`。
- 浏览器与原生覆盖链路 57 项，零跳过：区域输入与跨边界手势、识别纠正取消及确认后的游戏前台、搜索草稿和同一网页实例保留、浮标锚点、来源菜单绘制与命中、90% 网页缩放、VP8 播放及缩放后最终画面。证据：`out/verification/companion-fixes-focus-trace-browser/browser/results/`。最终缩放轨迹为原生几何 836×624、CEF 从 830×620 收敛到 835×624，符合 125% DPI 的整数 DIP 映射；该次没有焦点恢复或检查跳过。
- 会话 27＋36 项，零跳过：只接入已导入安装，拒绝旧快速添加接口，先导入后恢复正常使用。证据：`out/verification/companion-fixes-import-gate-sessions/`；对应策略与会话原生套件见 `out/verification/companion-fixes-import-gate-native.log`。
- 记录 40＋13＋10 项：编辑、重启恢复和删除回归。证据：`out/verification/companion-fixes-records-01/`。
- 自建 DX11／DX12 原生目标 119 项：覆盖图形状态恢复、鼠标区域与键盘归属、捕获丢失和游戏光标约束交还。证据：`out/verification/companion-fixes-cursor-native.log`。

已查看最大化游戏库实图，以及自建 DX11 窗口中来源菜单完整覆盖红色网页的实际画面；菜单背景的真实缓冲区回读为白色 `0xFFFFFF`，结果见 `out/verification/companion-fixes-visual-final/visual-result.json`。最终宿主均完成正常关闭；真实游戏、独占全屏和保护环境仍需对应实机验收。B 站播放保留为未通过项，按上文媒体依赖继续处理。

### 2026-10-23：游戏内入口、Steam 导入与全窗口无标题栏

独立构建位于 `out/build/steam-companion/app/Release/`。完整构建与六个原生测试套件通过；游戏会话套件曾被运行环境拒绝启动，单独获准重跑后通过。真实 CEF 游戏库 122 项与重启 7 项、窗口 61／10 项、会话 27／37 项、浏览器与 DX11 链路 43 项通过，均无跳过。正式游戏、独占全屏及保护环境仍按原有适配边界由实际游戏验证。

验证覆盖 Steam 封面框选、共享网格／列表偏好、全选、实际导入、重扫后的已导入禁选及窄窗口；游戏前台自动显示入口、点击只打开伴侣、首次手动页面、切出隐藏／切回恢复、多游戏状态、手动隐藏与退出；主界面、伴侣、入口和关联窗在激活／重绘后均无系统标题栏。原生错误提示与文件选择器实际创建后检查标题栏样式和取消结果。已查看 Steam 网格／列表／窄屏实图，以及激活后的完整原生伴侣和入口截图。

本轮补齐离屏缩放后的主动失效重绘，避免画面停在中间尺寸。缩放检查同时核对原生几何尺寸变化和 CEF 整数 DIP 到物理像素的映射，125% 等分数缩放下不要求两者尺寸数值相同。

证据：`out/verification/steam-companion-build-final.log`、`steam-companion-native-tests.log` 与 `steam-companion-session-native.log`，以及同目录的 `steam-companion-library-06/`、`steam-companion-window-09/`、`steam-companion-sessions-04/`、`steam-companion-browser-05/`。各次最终宿主均正常退出、CEF 关闭完成且无残留子进程；测试使用隔离 Profile。当前正在使用的旧实例未替换，需彻底退出旧实例后从新构建目录启动。

标题栏处理依据 [Windows 窗口样式](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-styles)、[非客户区激活](https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-ncactivate)、[客户区计算](https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-nccalcsize)及 [CBT 模态窗口通知](https://learn.microsoft.com/en-us/windows/win32/winmsg/cbtproc)；CEF 尺寸与重绘遵循固定版本 `cef_render_handler.h`、`cef_browser.h` 的正常接口。

### 模块 06 先前验证

完整构建、TypeScript／Vite 构建和 CTest 的 6 个套件全部通过。45 项真实 CEF／Win32 窗口检查验证了无标题栏、顶部拖动与四角命中、左右底栏及窄窗口无重叠、透明度调整后自动保存、保存失败回退、两组快捷键的实际系统注册与冲突拒绝、隐藏／收起／托盘恢复、条目隔离及软件重启恢复。主界面 111 项及游玩会话 56 项回归通过，会话检查有 1 项实际前台焦点因 Windows 限制明确跳过。

网页／原生链路 42 项通过、跳过 0 项，包含中文输入、视频状态、拖动缩放、浮标手势取消及旧位置像素恢复。CEF 在快速缩放时可能先回调中间尺寸，因此在 `OnPaint` 检查尺寸并通过其正常生命周期补发有限次数的最终尺寸通知，失败保留诊断和重新展开的恢复提示。

证据位于 `out/verification/module06-20261023/`：完整构建见 `build-inline-opacity.log`，原生套件见 `ctest-inline-opacity.log`，最终窗口检查见 `windows-inline-final/`，网页／图形链路见 `browser-inline-opacity/browser/results/`，会话回归见 `sessions-inline-final/`，主界面回归见 `regression-02/host/results/`。所有最终宿主实例退出码为 0，记录 `app.shutdown_complete`，子进程无残留；测试没有修改正式用户资料。

## 验证窗口的残影

2026-10-23 用户指出自建 `graphics verification` 窗口拖动后的残留。原因已定位到测试程序的 `--serve` 循环：此前只调用 `Present`，没有逐帧重绘背景，因此保留了以前绘入的伴侣像素。已改为每帧先绘制背景，再提交覆盖画面，并加入移动后旧位置的真实缓冲区像素回读检查。

该修复针对验证程序，不能据此宣称所有实际游戏均无残影。当前覆盖在游戏缓冲区上合成画面；实际游戏如果采用保留旧缓冲或局部重绘，需要在模块 02／12 的具体呈现路径中验证，不能用测试程序清屏替代兼容性证明。
