# 模块 02：覆盖链路与验证边界

2026-10-22 的基础验证当时没有本机游戏，由用户后续测试实际覆盖效果。2026-10-30 已补充真实 Muse Dash 的中文输入、可见候选与输入交还验证，以及 67 项零跳过的 CEF／原生回归，详见[伴侣输入修复与证据](COMPANION-WINDOW.md)。此说明继续区分基础实现、自建目标与真实游戏覆盖；模块 02 仍保持未勾选。

## 运行 2026-11-05 覆盖修复版

1. 完全退出旧版伴侣及仍加载旧组件的游戏，再运行 `out/build/windows-x64/app/Release/XinGameMate.exe`。保留旁边的 `XinGameMate.Overlay.dll`、`XinGameMate.Vulkan.json` 及原有 CEF／界面文件。
2. 沿用主界面的正常 Steam／快捷方式入口，或原有游戏入口。DX11／DX12 游戏可在已经开始运行后接入；游戏加载时间较长时保留组件等待画面，不再因 8 秒内没有首帧就卸载。
3. Vulkan 首次识别到一份安装的实际游戏程序后，宿主为该程序准备当前用户加载配置；如果这次游戏已经创建 Vulkan 实例，需在配置就绪后正常退出并重开该游戏一次。以后 Layer 可在宿主未运行时记录图形对象，宿主稍后启动或重开后仍可连接。不会要求改成无边框或关闭保护。
4. 如果仍没有入口，查看主界面“游戏详情 → 伴侣接入状态”。“等待游戏画面”保留组件，收到可绘制画面后自动继续；真正的接入／绘制失败保留阶段、原始代码及计数，可切回游戏按自定义唤出快捷键重试，或切出后再返回重试。失败不会把某款游戏直接改成永久“不支持”。

Vulkan 配置位于本机资料目录下的 `vulkan/`。启用范围只包含已导入、实际识别或玩家确认过的程序，不扫描安装目录下所有 exe 作为注入白名单。已有可写用户配置采用定向合并并保留原文备份，删除条目时撤销自己的启用段；无法安全合并时，游戏详情显示原因，DXGI 功能不因此停止。设置与生命周期取舍见 [ADR 0008](adr/0008-scoped-vulkan-loader-layer.md)。

## 2026-11-28：`v1.1.0` 权限不匹配诊断、游戏内快捷键可靠触发与 TSF／第三方中文输入法兼容

- **提权游戏与提权 Steam 识别**：普通权限下通过 `PROCESS_QUERY_LIMITED_INFORMATION` 与 `TokenElevation` 精准区分“宿主非管理员而目标进程提权（`privilege_mismatch`）”与“非提权但拒绝访问（`protected_process`）”，避免游戏加速器以管理员启动 Steam 后出现全量游戏静默无入口且 `host.log` 无记录的黑洞。
- **按需会话级提权与跨完整性兼容**：保留默认免提权启动，提供玩家主动触发的「以管理员身份重启」（经 `--gamemate-wait-pid` 等待旧宿主完整退出后再初始化 CEF，UAC 取消时旧宿主无损保留）。覆盖画面通道（`Shared`）与截图通道（`CaptureFrame`）显式配置当前用户＋管理员 DACL 与 Medium 完整性 SACL，使管理员模式宿主同时兼容普通权限与提权 DX11／DX12 游戏；为 `XinGameMate.GracefulQuit` 放行 UIPI 过滤，确保普通权限升级器仍能优雅通知提权宿主退出。界面与设置页诚实标注提权 Vulkan 游戏仍受 Loader 忽略 `HKCU` 限制，详见 [ADR 0015](adr/0015-privilege-mismatch-and-opt-in-elevation.md)。
- **游戏内快捷键可靠触发与双重切换修复**：修复自动显示悬浮入口后首次按唤出快捷键时 `ShellApp::RevealForeground` 展开后又被 `OverlaySession::Toggle` 立刻收起的双重切换缺陷；同时将配置的唤出／模式切换热键同步到共享通道，在覆盖组件中通过 `WindowProc`、`GetRawInputData` 与前台异步键态边缘检测协同触发并做双向 260ms 去重，防止游戏 RawInput／DirectInput／钩子拦截导致系统 `WM_HOTKEY` 无响应，并补充结构化热键诊断日志。
- **TSF 引擎（UE4／UE5 等）与第三方中文输入法兼容**：解决 Unreal Engine 等同时启用 TSF 并把焦点停驻在空禁用文档管理器（`GUID_COMPARTMENT_EMPTYCONTEXT`）的游戏导致微软拼音与第三方 TSF 中文输入法无法组词的问题——在严守 [ADR 0007](adr/0007-overlay-ime-candidates.md) 不改游戏 COM apartment、不强制 UI-less 的前提下，仅在伴侣可编辑区获得输入期间借用 Windows Cicero 为 `overlay_ime` 创建的可编辑 `ITfDocumentMgr` 焦点，结束编辑或切回游戏时原样恢复游戏原 `ITfDocumentMgr`；并补齐 `WM_IME_REQUEST`（`IMR_QUERYCHARPOSITION`）屏幕坐标响应、`WM_IME_SELECT`／`WM_INPUTLANGCHANGE` 路由、`WM_IME_CHAR` 上屏兜底与按需保留第三方原生候选 UI。

## 2026-11-27：`v1.0-2` 兼容阶段 1（DX12 晚接入、多覆盖层共存与 Agility SDK）

- **多 vtable 槽位分派与热补丁链共存**：`overlay_hook.cpp` 改为 8 槽位去重分派，覆盖 DX11／DX12 的 `CreateSwapChain`、`CreateSwapChainForHwnd`、`CreateSwapChainForComposition` 及 `CreateDXGIFactory2` 现代工厂；当目标入口已被 Steam `gameoverlayrenderer64.dll` 等前置覆盖层以 `EB F9` 热补丁挂钩导致 `MH_ERROR_UNSUPPORTED_FUNCTION` 时，安全沿跳转链（`EB` / `E9` / `FF 25`）串联挂钩。同步支持子窗口视口（`GetAncestor(..., GA_ROOT)`）与无 `OutputWindow` 的 DirectComposition 交换链（`overlay_renderer.h` `ResolveSwapChainTarget`）。
- **DX12 后缓冲区精确 Barrier 溯源（`queue_source = 3`）与 Agility SDK 动态探测**：同时挂钩传统 `ID3D12GraphicsCommandList::ResourceBarrier`（`-> PRESENT`）与 Enhanced Barriers `ID3D12GraphicsCommandList7::Barrier`（`-> LAYOUT_PRESENT`），按当前后缓冲区精确指针与同设备校验确认唯一 Direct 队列，保留“多队列歧义拒绝猜测、无关队列绝不误用”边界；首次见到来自应用本地 `D3D12Core.dll`（如 `ID3D12SDKConfiguration1::CreateDeviceFactory`）的新 `ID3D12Device` vtable 时按需补挂该设备对应的队列与命令列表钩子。
- **诊断快照落盘**：`OverlaySession::LogState` 完整输出 `api`、`present_calls`、`presents`、`queue_source`、`queue_pending`、`render_error`；`OverlaySession::Stop()` 退出前记录 `overlay.stopped`，等待态指标变化时记录 `overlay.waiting_updated`。
- **硬件合约与回归入口**：新增 CTest 套件 `native_overlay_dx12_hooks`（`overlay_tests --dx12-hooks <dll>`），在真实 D3D12 硬件与 D3D12 Debug Layer 启用下通过 46 项检查，无需前台焦点即可验证传统与 Enhanced Barriers `queue_source = 3`、`CreateSwapChainForComposition`、子窗口交换链与热补丁跳转解析；真实游戏（《Slay the Spire 2》等）与交互桌面像素回读套件 `native_overlay` 仍由用户本机验收。

## 2026-11-05：已完成的通用链路修复

- DXGI 同时接入 `Present`／`Present1`、`ResizeBuffers`／`ResizeBuffers1`。DX12 已有交换链从目标真实 Present 调用栈观察唯一、同设备 Direct 队列，不使用最近提交队列；无关队列不参与推断。普通缩放后重新确认，`ResizeBuffers1` 的轮换队列按后缓冲区关联，替代交换链创建前释放覆盖资源。
- Vulkan 通过官方 Layer 保存实例、设备、队列、Win32 surface 与交换链的所属关系，在游戏原等待信号之后合成同一 CEF 画面，再把完成信号交给原 Present。中文候选沿用 DXGI 的字宽、字形与命中规则，支持透明度、收起、缩放及宿主断开后重连；重连会使旧帧代数缓存失效，不因帧号复用显示上次内容。
- DXGI 与 Vulkan 路径保持共存，按当前线程的实际呈现调用链确定绘制归属。本机驱动的 Vulkan WSI 会继续调用 DXGI；已复现并修复双重绘制及把 Vulkan 误记成 DX12 的问题，不通过停用整个 DXGI 后端规避。预加载实例尚未创建交换链时继续等待，不误报必须重启；切换已确认条目时保持当前进程连接。
- 加载等待与失败分别表达。已加载但尚无首帧时不抢输入、不反复注入；实际画面到达后继续。真正失败按 PID、创建时间及窗口跟踪，并在明确的前台重入或手动操作时重试。日志只记录条目标识、进程身份、接入阶段、呈现计数、队列来源和错误代码，不记录凭据、聊天正文或完整启动参数。
- 本轮用户明确不让助手启动真实游戏，修复后的三款游戏与原有六款目标由用户自行实测。游戏正常启动入口、条目资料归属、独占全屏及保护要求不改。

### 本轮证据与复现

原生图形检查包含实际像素、已有交换链晚接入、无关／轮换队列、候选、透明混合、交换链替换、宿主重连以及复用帧号后的新内容。LoaderSettings 检查使用进程内注册表重定向：允许的程序确实加载 Layer，未匹配程序完全不加载本 DLL；不修改正式 Vulkan 注册项。真实宿主的隔离配置检查覆盖原有全局／专属配置保留、外部更新、无效 JSON 不覆盖、修复后恢复与删除游戏撤销。

Vulkan 的正常宿主／CEF 链路已通过 67 项、零跳过检查，包含实际微软拼音组合、候选翻页及鼠标选词、输入交还、网页与本地媒体。已查看游戏画面内的 `native-ime-width-long.bmp`，中文字形、候选位置及尺寸正常。最终共存链路证据：`out/verification/overlay-compat-20261105/cef-vulkan-final/browser/results/`；11 项隔离配置证据：`out/verification/overlay-compat-20261105/vulkan-config-final/vulkan-config/results/`。这些是自建程序与真实 CEF 证据，不改记为三款真实游戏通过。

完整构建及 10 个原生套件通过，见同目录 `build-final.log`、`ctest-final.log`；修改后端共存与加载路径后，受影响的图形及 Loader 检查分别通过，见 `coexistence-final.log`、`loader-portable-final.log`。DX11 的长加载、诊断、自动恢复及中文输入链路共 72 项零跳过通过，见 `cef-dx11-final/browser/results/`。原有会话保存／恢复共 63 项及窗口保存／恢复共 71 项通过、无跳过，分别见 `session-regression/`、`window-regression/`。各宿主正常关闭且未留下子进程。

```powershell
ctest --preset windows-x64
./scripts/verify-module02.ps1 -Suite browser -Compatibility -NativeIme
./scripts/verify-module02.ps1 -Suite browser -GraphicsApi Vulkan -NativeIme
./scripts/verify-module02.ps1 -Suite vulkan-config
```

开发构建增加固定为 `v1.4.357` 的官方 Vulkan 头文件，不需要安装 Vulkan SDK。已有离线 CMake 缓存如果缺少该新依赖，先配置一次 `-DFETCHCONTENT_FULLY_DISCONNECTED=OFF`，准备好后可恢复原离线设置。

## 2026-10-30：三款真实游戏悬浮入口不可见

用户报告：从宿主启动《博德之门 3》，经过启动器进入游戏后没有悬浮入口；直接进入《SILENT HILL f》《影之刃零》也没有入口，无法使用伴侣。此次目标是修复通用覆盖链路，而不是为这三款添加游戏名特例；原有六款适配目标保留。这是核心流程故障，不能以启动请求成功或覆盖组件加载成功作为完成依据。

### 修复前的只读调查结论

- 三款正式条目均保存正常 Steam 入口：`steam://run/1086940`、`steam://run/2947440`、`steam://run/4115450`。没有已保存的识别纠正绑定；不能将本次故障归为用户未从宿主启动，或要求重新添加实际程序来代替修复。
- 正式日志 `C:\Users\Xinlindeyu\AppData\Local\XinGameMate\logs\host.log` 在当日本地时间 14:21:56–14:22:04 出现 `session.started` → `overlay.component_ready` → `overlay.no_presentation`，之后还有 `overlay.attach_failed code=0`。日志缺少目标身份与失败阶段，尚不能将这些事件分别对应到三款游戏。
- 自动接入发生在前台窗口匹配、实际运行状态确认之后，见 [`ShellApp::UpdateForeground`](../native/shell_app.cpp)。DX12 仅在交换链创建钩子中保存真实呈现队列；接入前已创建的交换链没有该数据，渲染初始化返回 `E_PENDING`，最终可能触发 8 秒无呈现超时，见 [`overlay_hook.cpp`](../native/overlay_hook.cpp)、[`overlay_renderer.cpp`](../native/overlay_renderer.cpp) 与 [`overlay_session.cpp`](../native/overlay_session.cpp)。这是已确认的通用实现缺口；三款失败各自使用的图形接口及直接原因仍需复现。
- 当前只独立挂钩 `Present`、`ResizeBuffers` 和两种交换链创建入口；没有 `Present1`／`ResizeBuffers1` 独立路径，也没有 Vulkan、OpenGL、D3D9 绘制后端；目标仅允许 x64。识别到图形运行库不代表具备对应覆盖能力。
- 同一 PID、创建时间和窗口保持不变时，自动跟随不会因接入失败再次触发；错误日志又没有保留抛出异常时的具体失败阶段和原始错误，存在恢复与定位缺口。

微软文档确认 [DX12 的呈现使用创建交换链时传入的直接队列](https://learn.microsoft.com/en-us/windows/win32/direct3d12/swap-chains)。修复不能靠猜测最近提交的队列。按 [Khronos 的层接口](https://github.com/KhronosGroup/Vulkan-Loader/blob/main/docs/LoaderLayerInterface.md)实现 Vulkan 是独立的后端工作，不能由 DXGI 测试替代。游戏厂商也可能限制注入式覆盖，例如 [Bungie 的第三方兼容规则](https://help.bungie.net/hc/en-us/articles/360049199891-Destiny-2-PC-and-Third-Party-Application-Feature-Compatibility)；这类环境须采用厂商允许的集成，不以绕过保护实现无条件兼容。

### 本轮已确认的修复与验收范围

1. 在既有 C++ 宿主、游戏会话、CEF 离屏和共享画面架构内修复接入时序与真实进程交接，保留正常 Steam／快捷方式入口、启动器和条目资料归属。已运行游戏、外部入口启动及宿主重启后的接入仍须可用，不能新增“必须由宿主重新启动”的前提。
2. 解决 DX12 已有交换链接入，补齐实际使用的呈现入口与图形后端；按图形接口解决问题，不以游戏名白名单或加快轮询代替。为同目标提供明确恢复路径，禁止无状态的反复注入。
3. 记录必要目标标识、接入阶段与原始错误，区分已识别、组件就绪、实际呈现和可交互；不记录用户正文、凭据或完整启动命令行。单次接入失败不直接判为永久不支持。
4. 逐款完成“入口可见 → 点击或热键展开 → 真实中文输入及内容操作 → 收起／模式切换 → 输入交还”，并验证切出切回、显示模式／窗口重建、启动器退出、游戏退出及宿主重开。保留真正独占全屏、正常联网和原保护机制要求；桌面窗口、改无边框、关闭保护均不算替代通过。

`tests/overlay_tests.cpp` 现有“DX12 无确认队列时不绘制”检查证明安全拒绝，不能作为晚接入可用证据。优先复用 `verify-module02.ps1`、`verify-module05.ps1`、`verify-module06.ps1` 及实际游戏输入检查入口。自建程序结果与真实游戏结果分别记录，未实测项保留未验证状态。

用户已确认实施上述通用修复，并单独接受按程序启用的 Vulkan Layer；实际游戏由用户自行测试，助手只运行隔离夹具及本机回归。

## 当前使用入口

1. 在主界面添加或导入游戏，并从该条目点击“打开游戏”，或通过原有 Steam／快捷方式启动；启动请求不提前展开伴侣。
2. 实际游戏进入前台且匹配到条目后，显示关联的悬浮入口。点击入口或按 `Ctrl+Alt+0` 展开；该快捷键之后用于唤出／收起。切出游戏临时隐藏入口和伴侣，切回恢复原状态，退出游戏后不留下桌面入口。
3. 在操作模式使用键鼠操作伴侣和网页；右上角左侧的 Lucide 模式按钮或 `Ctrl+Alt+M` 可进入陪伴模式，将输入交回游戏。按该组合可恢复操作。
4. 搜索页提供预设搜索来源、游戏名关联和基础网页导航，用于验证本模块的网页链路。文件下载、外部应用唤起和宿主接口访问受到限制。
5. 右上角最小化按钮将伴侣收为约 44 DIP 的悬浮图标，点击图标或按 `Ctrl+Alt+0` 恢复原页面。收起会暂停媒体并保留网页，图标以外的输入交回游戏。用户侧不再提供单独断开覆盖入口；彻底退出软件时仍结束接入并清理资源。

接入前沿用实际游戏识别与安装匹配校验：Steam 条目按安装目录边界匹配，手动条目匹配已导入程序或已确认的安装关系，快捷方式先解析目标。启动请求和启动器不作为实际游戏运行的证明；识别与纠正规则见[游戏识别与游玩会话](GAME-SESSIONS.md)。两组快捷键可在设置中自定义；被占用时显示错误，不显示为已生效。

## 已实现的技术路径

- 可信 React 伴侣使用 CEF 离屏像素输出，外网页面使用独立的低权限客户端和 Web Profile，不注入宿主桥。网页与弹出控件合成后，经有界 BGRA 画面通道交给游戏侧组件。
- DX11 在原生呈现路径绘制，并恢复原有图形状态；缩放前释放覆盖持有的绘图资源。
- DX12 经 D3D11On12 使用创建、队列轮换参数或目标实际 Present 调用栈确认的对应队列。没有可靠队列时继续等待；不会通过“最近提交的队列”推断，也不对所有游戏队列插入等待。
- Vulkan 使用按程序启用的官方 Layer 与相同的有界画面、输入协议；不通过桌面置顶窗口替代游戏内绘制。
- 操作模式转发键鼠和中文组合输入，交接前释放已按下状态，陪伴／隐藏后归还游戏输入。支持原始输入读取的处理、鼠标限制恢复及目标窗口线程上的窗口过程安装与移除。
- 初始化、网页加载、数据库和窗口生命周期由宿主管理；DLL 的绘制回调只处理画面与输入。停止后组件不再工作，DLL 随目标进程退出释放；其他组件保留窗口过程链时拒绝可能形成调用环的再次接入。

## 当前限制

- **DX12 晚接入**：已补齐可从目标真实 Present 观察到对应队列的路径；没有可靠线索或同次调用出现多条候选队列时仍不猜测。具体游戏、其他覆盖组件与驱动组合需要实测。
- **Vulkan**：需要支持 LoaderSettings／`app_keys` 的 Loader，本机验证版本为 1.4.357；首次启用前已初始化的游戏需重启一次。当前使用具备图形能力的呈现队列，独立仅呈现队列与受保护交换链未适配。提权进程可能忽略 HKCU 配置，多个有效配置、系统级配置冲突及只读文件会报错，不自动提权或覆盖其他工具设置。
- **其他后端**：D3D9、OpenGL 和 x86 游戏仍没有对应覆盖组件，本轮不将它们标为已支持。
- **真实环境**：已验证 Muse Dash 的 DX11 中文输入与候选流程；其他游戏、真正独占全屏、正常保护环境、音画同步及游戏性能仍需分别验证。候选数据来自本机微软拼音，未以默认空格上屏代替可见候选与实际选词检查；第三方输入法未实测。不会修改游戏保护设置，也没有通过关闭保护来取得验证结果。实际视频网站的独立媒体验证见[伴侣窗口说明](COMPANION-WINDOW.md)。
- **业务范围**：本模块不代表多标签页和重启恢复、完整视频状态、自动游戏识别、记录编辑或 AI 已完成。

## 自动检查与复现

正常构建后运行：

```powershell
ctest --preset windows-x64
./scripts/verify-module02.ps1
```

本轮为避开已有输出目录的 CMake 混用及旧测试文件占用，使用独立构建目录。相应入口为：

```powershell
./scripts/verify-module02.ps1 -BuildDirectory out/build/module02-final
```

CTest 分别检查宿主策略、真实 SQLite 游戏库，以及自建 DX11／DX12 交换链上的画面、缩放、图形状态恢复、按键交接和组件停止。CEF 验证脚本使用隔离资料目录，经正常宿主入口检查界面、低权限网页、本地 HTTP 媒体、输入与关闭流程；Windows 不授予前台焦点时，对应原生输入项目必须明确记为跳过，而非通过。

本地视频素材是 Chromium 官方的 `bear-320x240-video-only.webm`，仅用于测试，不进入应用分发。验证脚本在 `.deps/test-media/` 准备并校验 SHA-256 `744978d48d76ab0a251cfa42e67ebbfadbd34afdb0c61579022c5a5484ad8504`。[素材说明](https://chromium.googlesource.com/chromium/src/+/main/media/test/data/README.md)

本轮证据集中在 `out/verification/module02-20261022/`，各次运行分别保留，失败记录不覆盖为成功。应以最后一次对应检查的 JSON、日志及截图核对结果，不将历史检查数量或本地夹具结果当作真实游戏验收。

本轮有效结果：

| 检查 | 结果 | 证据（相对上述目录） |
| --- | --- | --- |
| CTest | 69 项策略、22 项游戏库、50 项原生图形检查通过 | `ctest-final.log` |
| 主界面回归 | 94 项通过，正常退出，子进程无残留 | `host-final/host/results/host-smoke.json`、`shutdown.json` |
| CEF／原生链路 | 26 项通过，跳过 0 项，正常退出 | `cef-final13/browser/results/browser-smoke.json`、`shutdown.json` |
| 可见桌面伴侣画面 | 已查看真实合成截图，网页及中文输入可见 | `cef-final13/browser/results/desktop-web.bmp` |

视频检查使用本地 HTTP 提供的固定 VP8 素材，已验证解码、画面通道更新与隐藏暂停；不代表真实网站的编码、音频、登录或网络条件通过。

早期自动测试曾因前台焦点切换失败误选 Edge 窗口，覆盖会话已停止。现已增加所选游戏路径校验，以及仅限显式测试模式、严格匹配合成程序绝对路径的测试入口。旧测试 DLL 可能保留在对应 Edge 进程中，随该进程退出释放；本轮未关闭用户浏览器，最终产物使用独立目录。

## 2026-10-22：伴侣精简与悬浮入口补充

已移除展开窗口中的 Logo、游戏名称、来源、连接说明和用户侧断开覆盖功能。右上角保留模式切换与最小化两个 Lucide 图标，底部只留快捷键。收起后使用同一宿主和 CEF 画布显示约 44 DIP 的悬浮图标，原网页与页面状态保留，媒体暂停；展开后等待玩家手动继续播放。游戏侧仅绘制图标区域，其余输入交回游戏，浮标按下与松开跨越边界时不会误展开。

窗口样式切换沿 Win32 原有窗口生命周期，使用 `SWP_FRAMECHANGED` 应用样式、`SWP_NOACTIVATE` 避免收起抢焦点，参见 [SetWindowPos](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowpos) 与 [SetWindowLongPtrW](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowlongptrw)。完整画布通过已有覆盖通道投影，收起时裁切至图标区域，不缩小整个网页。

本次证据根目录为 `out/verification/companion-compact-20261022/`，以下路径相对此目录：

| 检查 | 结果 | 证据 |
| --- | --- | --- |
| 完整构建 | CMake、C++ 与 TypeScript/Vite 通过 | `build-final.log` |
| 原生检查 | 69 项策略、22 项游戏库、81 项原生图形检查通过；包括 DX11／DX12 的 44／66 像素裁切与展开恢复 | `ctest-final.log`、`ctest-detail-final.log` |
| 主界面回归 | 94 项通过，退出码 0、无子进程残留 | `cef/host/results/host-smoke.json`、`shutdown.json` |
| CEF／原生链路 | 最终 35 项通过，跳过 0 项；包含桌面与游戏侧收起、浮标点击、跨边界手势、原网页保留、视频暂停及输入归还 | `cef-visible/browser/results/browser-smoke.json`、`shutdown.json` |
| 视觉自查 | 已查看 624 × 441 展开画面与 44 × 44 悬浮入口截图；网页区域超过窗口高度一半 | `cef-visible/browser/results/companion-expanded.png`、`companion-floating.png` |

隐藏原生窗口的 `PrintWindow` 截图可能为空，最终截图使用可见隔离测试窗口并检查实际绘制内容，先前失败记录保留。本轮使用自建图形目标和本地 VP8 素材；真实游戏、真正独占全屏、正常保护环境、实际视频网站及游戏性能仍未验证，不据此勾选整个模块 02 或 06。
