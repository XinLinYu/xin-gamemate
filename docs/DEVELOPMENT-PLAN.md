# Xin GameMate 开发待办清单

状态：当前版本 **`v1.3.0`**（正式显示名称 **`Xin GameMate`**，发布者 **`Xinlindeyu`**）。详见 [v1.3.0 发布说明](RELEASE-V1.3.0.md)、[v1.2.0 发布说明](RELEASE-V1.2.0.md)、[v1.1.0 发布说明](RELEASE-V1.1.0.md) 与 [v1.0.0 发布说明](RELEASE-V1.0.md)。

2026-12-01 `v1.3.0` 兼容阶段 2 与内置浏览器默认桌面版持久视图升级（含 [ADR 0017](adr/0017-x86-overlay-helper-and-legacy-backends.md) 与 [ADR 0018](adr/0018-default-desktop-web-view-and-sticky-preference.md)）：
- 同步补齐 `v1.2.0` 记录与用户实机／实网验收结论：模块 **02、08、09、12** 及 **`v1.0-4`** 正式收口勾选 `[x]`；模块 **11** 已完成必验服务商 **DeepSeek** 的多轮问答、长对话摘要、来源跳转与多模态截图提问实测，模块 **10 / 11** 因 GLM / Qwen / Doubao 暂缺真实 API Key 仍严守口径保留未勾选 `[ ]`（标记为条件具备时复测，不阻塞新版本迭代）。
- 完整落地 **`v1.3.0`**：内置攻略浏览器改为默认桌面版（电脑端）并以`软件共享资料`持久记住玩家手切视图（0 标签可切、多标签统一同步）；补齐内置短生命周期 `XinGameMate.OverlayHelper.x86.exe` + `XinGameMate.Overlay.x86.dll` 及 **Direct3D 9 / OpenGL**（x64 + x86）原生覆盖与纯净抓帧；缩短 64 位 Vulkan 首次识别等待至 2 秒并增加单进程单次不抢焦点托盘轻提醒；将主界面与游戏详情的`伴侣兼容状态`升级为基于真实覆盖出图／确定性障碍的本地持久化自动判别（升级新版本自动重置旧版「不支持」重验）。多平台游戏来源扩展（兼容阶段 3：Epic / Ubisoft Connect / EA App）为下一规划版本 **`v1.4.0`**；中短期维持中文 Windows 11 玩家核心定位（`README_EN.md` 作开源仓库门面，暂不做全量多语言 UI，自定义 OpenAI 兼容模型接入留待后续独立评估）。

2026-11-30 `v1.2.0` 竖屏比例化伴侣与移动端网页视图升级（含 [ADR 0016](adr/0016-portrait-proportional-companion-and-mobile-web-view.md)）：
- 游戏内伴侣窗口全面升级为 `9:16` 竖屏修长形态与右侧默认停靠，按目标游戏画面高度比例自适应（`window.settings` v3），并统一改用目标游戏窗口所在显示器 DPI，彻底解决 4K / 2K / 1080p 画面占比悬殊与多屏 DPI 错配；
- 补齐四边／四角自由缩放、系统与覆盖层自绘双向缩放光标、左／上边缘缩放锚定、双击顶栏一键还原，并将覆盖共享帧缓冲扩容至 `2560 × 2160 px`（协议 `v9`）；
- 内置攻略浏览器默认启用移动端网页视图与 `100%` 缩放，支持按单个标签页一键切换桌面版与常见移动子域规范化。

2026-11-28 `v1.1.0` 兼容与体验升级（含 [ADR 0015](adr/0015-privilege-mismatch-and-opt-in-elevation.md)）：
- 权限不匹配显式诊断、按需会话级「管理员模式」提权重启与跨完整性共享通道（兼容加速器提权 Steam 与普通权限游戏）；
- 通用游戏内快捷键可靠触发修复（消除首次按键双重切换并增加游戏进程内键盘/RawInput/热键协同去重检测）；
- 通用 TSF 引擎与第三方中文输入法兼容修复（适配 UE4/UE5 等禁用 TSF 文档管理器的游戏，支持 `IMR_QUERYCHARPOSITION` 定位与 `WM_IME_CHAR` 兜底）；
- 安装目录 AppContainer/LPAC 沙箱只读执行权限加固，以及顶栏「管理员模式」对齐与卡片「打开游戏」按钮交互修复。

2026-11-27 复盘与里程碑重整（`grill-with-docs` 共识，含 [ADR 0012](adr/0012-screenshot-question-capture-storage-and-window.md) 与 [ADR 0013](adr/0013-inno-setup-user-scope-installer.md)）：
- 采用**双层跟踪结构**：开发交付进度按里程碑推进，真实网站、模型密钥与真实游戏验收单列于文末**用户人工实网与实机验收矩阵**，继续严守“模拟／回环不替代真实环境验收”的红线。
- **`v1.0` 收口主线（已完成）**：① **小黑盒网页搜索来源**（内置 CEF 直开官网免登录搜索页）→ ② **兼容阶段 1**（DX12 晚接入、Steam 覆盖共存、Agility SDK 与诊断快照）→ ③ **截图提问**（解冻纳入 `v1.0`，覆盖层纯净抓帧 + `Ctrl+V`、单轮最多 5 张、独立 JPEG 附件与五图有界滑窗）→ ④ **模块 12**（全流程联调、性能基线、Inno Setup 用户级安装程序 + 便携 ZIP）。
- **`v1.3` / `v1.4` 后续扩展**（因 `v1.1.0` 与 `v1.2.0` 优先交付高频实玩痛点升级而顺延重编号）：`v1.3` 推进**兼容阶段 2**（x86 + OpenGL + D3D9 + Vulkan 首次引导 + 自动伴侣兼容状态判别），`v1.4` 推进**兼容阶段 3**（Epic / Ubisoft Connect / EA App）。

2026-11-05 覆盖专项：补齐 DXGI 已有交换链、呈现入口及长加载恢复，并接入仅对已确认程序启用的 Vulkan Layer。运行、检查入口与具体后端范围见[覆盖验证说明](OVERLAY-VALIDATION.md)。

依据：[软件设计](../WORKSPACE-DESIGN.md)、[技术设计](TECHNICAL-DESIGN.md)、[交互流程](INTERACTION-DESIGN.md)、[界面设计](UI-DESIGN.md)。技术组合沿用已确认的 C++ / Win32、C++ 原生覆盖组件、CEF、React / TypeScript / Vite、SQLite 与 DPAPI。

2026-10-21 主界面专项：用户选定 A，并要求批注直接在软件中实现，因此本次提前接入游戏库、导入／启动所需的最小本机数据与桌面伴侣容器。完整构建、54 项宿主策略、22 项游戏库检查和 51 项真实 CEF 界面检查通过；界面要求见[界面设计](UI-DESIGN.md)，检查入口位于 `tests/`，生成的验证数据与日志保留在本机 `out/verification/`。未完成原生覆盖、游戏识别、DPAPI、完整伴侣业务或真实 Steam 游戏启动验收，不据此勾选 02／03／04／06。

## 执行约定

- 按 01 至 12 顺序完成。先打通宿主、覆盖、输入与浏览器的基础链路，再建设依赖这些能力的业务模块；不能把基础链路未解决的问题留到全部界面开发之后。
- 每个模块按“补齐必要设计细节 → 实现 → 验证 → 回写结果”推进，只设一个模块级复选框，不按按钮、接口或文件拆分任务。完成当前模块及其对应验证后，再推进下一模块。
- 勾选表示模块范围内的功能与适用的正常、空白、加载、失败及恢复流程已经实现并验证。完成时在该项下补充完成日期、验证方式和证据，并同步更新文末总进度与下一执行项；未验证的部分明确保留，不能将文档论证、模拟结果或静态检查记作真实游戏及网站验证。
- 各模块交付时同步处理界面可读性、键盘操作、保存失败反馈与必要的诊断日志，日志不包含密钥、完整对话等敏感内容。后续模块接入既有存储、窗口和任务生命周期，不另建相互绕过的处理流程。
- 具体依赖版本与第三方接入在对应模块实施前复核官方资料。未决细节随模块细化，当前不追加需求访谈；需求范围仍以软件设计为准。最终成品由用户自行验收，开发自查与用户验收分别记录。

## 开发清单

- [x] **01｜工程基础与桌面宿主**

  范围：确定工具链、依赖版本与分发条件，建立正常构建入口；完成 C++ / Win32 宿主、CEF 生命周期、本地 React 资源加载，以及可信界面与宿主之间的受控通信。搭建主窗口、托盘和窗口生命周期的基础承载，不提前填充业务功能。

  完成条件：在目标 Windows 11 环境可构建、启动、显示本地界面并正常退出，相关进程与资源可释放；本地界面和外部网页的权限边界有明确方案，形成后续模块可复用的运行基础。

  实施记录（2026-10-20 至 2026-10-21）：已建立固定版本依赖、CMake/PowerShell 构建入口、启用沙箱的 CEF bootstrap/DLL 宿主、专用本地资源来源、受控消息路由及 Win32 主窗口/托盘/关闭流程。未提前实现业务模块，工程说明见 [ENGINEERING-FOUNDATION.md](ENGINEERING-FOUNDATION.md)。

  完成日期：2026-10-21。已验证：完整构建、TypeScript/Vite 生产构建、38 项策略检查和 22 项真实 CEF 宿主集成检查通过。实际显示本地 React、通信往返、非法请求拒绝、外站/弹窗拦截、托盘注册、窗口隐藏/恢复均通过；已修复 CEF 关闭状态判断及重复窗口销毁问题，测试主进程退出码为 0，主进程及子进程无残留，窗口仅销毁一次，并记录 `app.shutdown_complete`。

  证据：`out/verification/close-fix-build.log`、`out/verification/host-smoke.json`、`out/verification/shutdown-test.json`、`out/verification/profile-close-final-20261021/logs/host.log`，另有三个窗口尺寸的 CEF 截图。实际 Win32 窗口显示、关闭询问及取消后继续使用已检查；系统托盘菜单鼠标操作与最终视觉验收留待用户人工核对。上述结果不代表游戏覆盖、真实外站、视频、安装包或独立机器验证通过。

- [x] **02｜原生覆盖、输入与浏览器链路验证**

  范围：在首批目标中的代表性真实游戏中，先打通悬浮内容呈现、CEF 像素或纹理输出、输入接管与归还；验证必要的网页输入、中文输入法、弹出控件和视频呈现。按实际图形接口验证对应路径，并记录显示模式、联网及保护状态，为后续功能建立可复现的基础链路与性能基线。

  完成条件：取得符合目标显示模式与保护条件的真实证据，完成“游戏中唤出 → 操作网页内容 → 交回游戏输入”的基础流程。不能以桌面置顶、切换无边框或关闭保护代替真正独占全屏及正常保护环境的验证；尚未解决的基础链路不记为完成。六款游戏的完整业务适配在 12 汇总验证。

  实施记录（2026-10-22）：已接入可信伴侣的 CEF 离屏输出、独立低权限网页客户端、合成画面与有界输入通道，以及 DX11／DX12 原生覆盖组件。提供 `Ctrl+Alt+Space` 手动接入当前前台窗口并唤出／收起、`Ctrl+Alt+M` 切换操作／陪伴模式；右上角模式和最小化图标共用一行，最小化收为约 44 DIP 的悬浮入口，点击入口恢复原页面。已删除用户侧断开覆盖功能；快捷键自定义仍属于 06。搜索页面用于本步网页链路验证，多标签页、恢复及完整视频业务仍分别属于 08／09。

  验证边界：本机无游戏，用户已明确真实游戏覆盖效果后续自行测试。本步的自建图形目标与本地网页夹具分别记录，不代替真实游戏、真正独占全屏、正常保护环境、实际视频网站或游戏性能结果。后端取舍见 [ADR 0005](adr/0005-native-overlay-frame-channel.md)，验证入口为 `scripts/verify-module02.ps1` 和 CTest 的 `native_overlay`。尚未达到整体验收条件，保留本模块未勾选。

  2026-11-05 修复：DX12 可从目标真实 Present 调用栈恢复对应队列，保留不猜测最近队列的边界；`Present1`、`ResizeBuffers1` 及轮换队列已接入。首帧等待不再过早卸载，主界面可查看接入诊断。Vulkan 后端与按程序启用的 LoaderSettings 已实现，正常宿主／CEF 的 67 项零跳过检查及隔离配置检查通过；真正独占全屏、保护环境、三款报告游戏及其他后端的范围仍按[覆盖验证说明](OVERLAY-VALIDATION.md)分别记录，不提前勾选整模块。

  2026-11-27 启动期覆盖修复与兼容排查：修复游戏启动加载期间 UI 线程短暂阻塞导致窗口子类化超时（`install_hooks code=50`）的问题，窗口子类化改为幂等安装并在 8 秒窗口内分次重试，宿主将组件就绪等待延长至 12 秒并仅对瞬态超时提供有限次自动重试（已实测恢复《Muse Dash》DX11 与《Kingdom Rush Vengeance》DX12 悬浮入口）。同日排查出两类剩余通用兼容缺口：《Raging Loop》因 32 位 x86 架构被拒（`stage=architecture code=216`），《Slay the Spire 2》（Godot 4.5 x64 D3D12）因晚接入阶段队列识别与 Steam 覆盖层共存未出图（`stage=presentation_entry code=258`）；上述完整兼容与多平台扩展工作已统一写入文末[后续游戏兼容与多平台扩展待办](#后续游戏兼容与多平台扩展待办)。

  本机验证（2026-10-22）：独立目录完整构建通过；CTest 的 69 项宿主策略、22 项游戏库与 50 项原生图形检查通过，覆盖自建 DX11／DX12 目标的像素读回、缩放、图形状态恢复、按键交接与停止。最新主界面 94 项真实 CEF 回归通过；网页／原生链路 26 项检查通过，未跳过项目，包含中文组合和提交、指定原生目标输入、模式交接、本地 VP8 解码与画面更新、隐藏暂停、权限拦截以及异步关闭后重开。两个宿主检查进程退出码均为 0、子进程无残留，记录 `app.shutdown_complete`。证据：`out/verification/module02-20261022/ctest-final.log`、`host-final/host/results/host-smoke.json`、`cef-final13/browser/results/browser-smoke.json` 及各自的 `shutdown.json`。这些仍不是实际游戏验证。

  同日伴侣精简补充：已落实标题与说明移除、右上角模式／最小化图标、收为悬浮入口及点击恢复原页面。完整构建、69 项策略、22 项游戏库、81 项原生图形检查通过；主界面 94 项回归通过，最终 CEF／原生链路 35 项通过、跳过 0 项，正常退出且无子进程残留。已查看展开与浮标实图，证据在 `out/verification/companion-compact-20261022/`，详细说明见[覆盖验证说明](OVERLAY-VALIDATION.md)。

  用户实机验收收口（2026-12-01）：用户确认 DX11 / DX12 / Vulkan x64 覆盖呈现、中文输入、热键与输入交还等真实游戏链路已全部测试完毕且无问题，模块 02 正式勾选完成；x86 / OpenGL / D3D9 覆盖扩展按规划由 `v1.3.0` 兼容阶段 2 承接。

- [x] **03｜本机数据与凭据基础**

  范围：完成 SQLite 存储入口、稳定游戏条目身份、软件共享资料与条目资料的归属、本机数据目录，以及 DPAPI 凭据保护；建立保存、恢复和确认删除的统一流程。后续功能按实际需要接入，不增加云同步或备份导出导入。

  完成条件：经正常宿主入口保存的资料在重启后可恢复，两个同名游戏条目的资料保持独立；凭据可安全保存和使用，错误可诊断且不泄露密钥。删除与迟到写入的处理边界明确，后续模块沿用同一流程。

  完成日期：2026-10-22。已将现有游戏库接入统一 `LocalData` 存储入口，保留原目录、SQLite 数据及稳定条目 ID；旧两表数据库事务升级至版本 1，新增带级联外键的条目资料及软件共享凭据。凭据由 Windows 用户范围 DPAPI 加密，可信界面仅可保存、查询是否保存及删除，明文仅在原生使用期间解密。确认删除按事务清理关联资料并使旧候选失效，重新导入分配新 ID，原条目的迟到写入被拒绝。设计、目录与接入约定见[本机数据说明](LOCAL-DATA.md)。

  本机验证：独立目录完整构建与 TypeScript/Vite 构建通过；83 项宿主策略、26 项游戏库、52 项本机数据及 81 项自建原生图形检查通过。真实 CEF 宿主经同一隔离 Profile 连续启动四次，66 项检查覆盖正常保存、同名隔离、重启恢复、取消／确认删除、迟到拒绝、共享资料保留和凭据删除持久化。原有 94 项主界面与 35 项网页／原生链路回归通过，浏览器检查跳过 0 项；上述六次宿主检查均退出码 0、CEF 正常关闭且无子进程残留。

  证据：`out/verification/module03-20261022/full-build-ready.log`、`ctest-final.log`、`data-host/` 下四阶段结果及关闭记录、`regression/host/results/host-smoke.json` 与 `regression/browser/results/browser-smoke.json`。可复现入口为 `scripts/verify-module03.ps1` 与 CTest 的 `local_data`。使用虚构凭据和隔离数据，未修改正式用户资料；真实模型服务鉴权与业务配置界面仍属 10，记录编辑属 07，实际网站登录与真实游戏覆盖的原有验证边界保留。

- [x] **04｜主界面与游戏库**

  范围：依据界面设计完成主界面和游戏详情；实现本机已安装 Steam 游戏的检索、勾选与全选导入，以及程序、快捷方式等手动添加。实现安装去重、来源区分、条目移除二次确认和已接入资料的清理；Steam 游戏经 Steam 入口启动，其他来源按保存的入口启动。

  完成条件：可以完成“导入 → 查看详情 → 发出启动请求 → 移除”的流程，重启后游戏库保留；重复导入不会丢失资料。准确区分启动请求已发出、实际运行、待验证与不支持，实际运行识别由 05 完成；不支持状态使用红色 Lucide 警示图标与文字。

  完成日期：2026-10-22。沿用 A 浅色游戏库，补齐从游戏名称打开的详情弹窗、保存的启动入口、兼容原因与适用条件，以及启动请求和实际运行的独立状态。保留封面“打开游戏”、搜索／来源筛选与网格／列表。详情失败可重试，从详情移除先退出再二次确认，明确来源、清理范围与保留内容；复用 03 的事务清理及迟到写入拒绝流程。已发出启动请求但伴侣打开失败时保留真实请求结果，不误报为请求发送失败。

  安装去重：Steam 继续依据规范化安装目录；手动添加在原入口路径识别之外，对无参数、工作目录未指定或与程序目录一致的普通程序快捷方式识别同一目标。重复添加沿用原 ID、名称、启动入口及资料，不迁移或合并已有记录；带参数、不同工作目录及不能确定目标的快捷方式保守保持独立。

  本机验证：独立目录完整构建与 TypeScript/Vite 生产构建通过；83 项宿主策略、36 项游戏库及 52 项本机数据检查通过。真实 CEF 主界面 111 项检查与重启后 7 项检查通过，覆盖详情内容、键盘退出及焦点、1120／390 宽度、启动请求／失败、完整移除确认与重开恢复；两个实例均退出码 0、CEF 正常关闭、子进程无残留。另以隔离浏览器夹具核对 11 项呈现与恢复行为，包括详情加载／失败重试、红色 Lucide“不支持”及条件、伴侣失败不抹去启动请求、候选单选／全选、导入失败保留选择及重试。

  证据：`out/verification/module04-20261022/build-final.log`、`ctest-final.log`、`cef/host/host-smoke.json`、`cef/restore.json`、两次 `*-shutdown.json`、两种宽度的 `game-details-*.png` 及 `ui-fixture.json`。可复现宿主入口为 `scripts/verify-module04.ps1`；隔离浏览器使用 `tests/serve-ui-fixture.mjs`，其结果仅证明界面呈现，不能替代真实存储或游戏兼容证明。本机 Steam 清单与 exe／lnk 启动使用测试安装记录、真实 SQLite 和系统签名程序检查；未启动真实 Steam 游戏。生产兼容状态统一待验证，实际运行识别仍属 05，真实游戏覆盖、性能及最终人工验收保留原边界；本轮未运行 02 的覆盖检查。

- [x] **05｜游戏识别与游玩会话**

  范围：识别由本软件、Steam 或桌面入口启动的已导入游戏，区分启动器与游戏进程；完成自动关联、手动纠正与匹配关系持久保存。多游戏时关联唤出前的前台游戏，建立每个条目的本次游玩状态；2026-10-23 用户确认先在主界面导入，未导入程序不接入覆盖，也不提供游戏内快速添加。

  完成条件：启动、退出、切换和纠正后资料归属正确，启动器变化不会被误判为游戏退出；同名不同安装不混用资料。取消添加不创建条目或改动其他记录，后台识别不自动展开窗口。

  完成日期：2026-10-23。新增原生 `GameSessions` 服务，复用 CEF 后台调度、稳定条目 ID、既有数据库与窗口生命周期。以真实程序路径、PID／创建时间、存活句柄和窗口／图形线索识别安装，平台客户端和疑似启动器不自动计为实际游戏；不使用启动请求 PID 或同名推断。共享程序无法区分安装时保留待确认；无法读取前台或后台检查失败时不改关联、不将旧状态继续标成已确认运行。游戏库与详情分别呈现运行状态、启动请求和兼容结论。

  唤出先记录前台进程，切换与覆盖接入均核对同一身份及已导入安装的允许路径。内容导航旁提供 Lucide“纠正游戏识别”入口，在同一覆盖弹层内显示程序位置和目标条目启动入口，不激活桌面宿主；纠正匹配使用原生保留的 `recognition.*` 条目资料，同一路径的替换使用事务。条目导入只通过主界面进行；取消、原生关闭、消费或删除后旧令牌失效，原生事件即时同步弹层令牌。条目删除级联清理匹配并拒绝迟到操作，临时查看其他条目不回写匹配或合并记录。

  每个条目分别维护本次游玩的存活进程、首次标记和上次页面；新一轮实际进程出现及软件重开后首次回到记录，同次再次唤出保留页面且不重载整个界面。2026-10-23 交互更新：实际游戏进入前台后仅显示悬浮入口，手动展开才消费首次标记；切出临时隐藏、切回恢复原状态，手动隐藏者继续隐藏。当前游戏退出隐藏其入口和伴侣，最后一个游戏退出仅保留托盘与后台任务，主界面不自动弹出；真正退出先停止识别，再沿用既有 CEF 清理，不终止游戏。纠正弹层固定头部／操作栏，仅内容滚动；原生关闭按取消处理，重新打开生成新令牌。接入与使用规则见[游戏识别与游玩会话](GAME-SESSIONS.md)。

  初版实现的本机验证：完整原生与 TypeScript/Vite 构建通过；94 项宿主策略、36 项游戏库、52 项本机数据和 34 项会话检查通过。会话检查使用真实自建进程、启动器和 SQLite，覆盖外部启动、窗口隐藏后继续运行、启动器及同伴退出、两次扫描间进程替换、同名安装、Steam 目录边界、纠正持久化、共享程序歧义、创建时间过期及删除。真实 CEF 会话两阶段 25／31 项共 56 项通过，原有主界面 111 项与重启 7 项回归通过；四次宿主均退出码 0、CEF 正常关闭、子进程无残留。初版曾检查游戏内添加实图，该入口已按本轮决定移除；最新修复与证据见[伴侣窗口说明](COMPANION-WINDOW.md)。

  证据：`out/verification/module05-20261023/full-build-final.log`、`runtime-final.log`、`ctest-final.log`、`cef-verified/save.json`、`restore.json`、两次关闭记录和截图，以及 `library-regression/` 的主界面、重启和关闭结果。可复现入口为 `scripts/verify-module05.ps1` 和 CTest 的 `game_sessions`。

  验证边界：一次实际前台焦点检查因 Windows 未授权而明确跳过，指定真实测试窗口的关联路由单独通过，不将其记为物理快捷键／实际前台验证。测试程序只加载图形运行库供识别，不进行覆盖绘制；本轮未运行 02 的图形套件。真实 Steam 客户端、具体游戏启动器、保护环境、实际前台及游戏内覆盖和性能仍需实测；当前兼容状态继续待验证。记录编辑、浏览器多标签与完整窗口设置仍由 07／08／06 接入，本项不据此提前勾选。

- [x] **06｜伴侣窗口、操作模式与托盘设置**

  范围：完成桌面及游戏内悬浮入口、伴侣窗口和“记录／搜索／AI”导航；接入两组可自定义快捷键、操作与陪伴模式、点击穿透、移动缩放与透明度。按游戏保存窗口设置，处理首次与后续唤出路由、软件重开、游戏退出、多屏变化，以及隐藏、收起、托盘恢复和主界面关闭选择的区别。

  完成条件：唤出、模式切换和收起后输入归属正确，窗口可恢复且不会落到不可操作区域；首次进入记录页，之后恢复上次页面，记录内容由 07 接入。主界面关闭询问、记住选择、设置修改与彻底退出按既定规则工作，托盘不可用时保留可操作入口。

  完成日期：2026-10-23。保留两组默认快捷键并在主界面设置中修改，原生注册及保存成功后才生效，冲突保留旧组合。补齐桌面陪伴模式与点击穿透、隐藏／收起／托盘恢复及空入口路由；每次展开回操作模式，首次／后续页面继续沿用游玩会话。伴侣移除 Windows 标题栏，保留顶部拖动及边缘缩放；底部左侧常驻透明度滑块，调整即保存，右侧快捷键靠右对齐，最低保留 30% 可见度。位置、大小按条目分别保存桌面与游戏内设置，透明度共用；窗口越界时回到可操作区域，切换条目后的旧保存请求被拒绝。记录编辑及 AI 问答仍分别由 07／11 接入。说明见[伴侣窗口](COMPANION-WINDOW.md)。

  本机验证：完整构建及 TypeScript／Vite 生产构建通过，CTest 的 6 个套件全部通过，包含 DX11／DX12 像素回读、透明度及缓冲区缩放。两次真实 CEF 宿主的 45 项窗口检查通过，覆盖系统热键注册与冲突、自动保存、数据库锁定时回退、无标题栏的客户区／拖动／四角命中、窄窗口底栏排布、按条目隔离及重启恢复。网页／原生链路 42 项检查通过、跳过 0 项，覆盖网页输入与媒体、拖动缩放、浮标手势与取消，以及移动后旧位置恢复背景色。原有主界面 111 项回归与游玩会话 56 项检查通过；会话检查有 1 项实际前台焦点因 Windows 限制明确跳过。各宿主均正常退出、CEF 关闭完成、子进程无残留。

  证据：`out/verification/module06-20261023/build-inline-opacity.log`、`ctest-inline-opacity.log`、`windows-inline-final/`、`browser-inline-opacity/browser/results/`、`sessions-inline-final/` 及 `regression-02/host/results/`。验证入口为 `scripts/verify-module06.ps1`，同时复用 02／05 回归入口。用户指出的验证窗口残影已定位为测试程序未逐帧重绘背景，并已修复及像素检查。上述结果不证明真实游戏、真正独占全屏、正常保护环境、局部重绘游戏路径、显示器实际拔插或性能通过；这些仍保留在 02／12 的实际适配验收中，不据此勾选 02。

- [x] **07｜待办事项与备忘录**

  范围：在主界面和伴侣中完成待办的添加、编辑、完成与删除，以及纯文本备忘录的添加、编辑和删除；支持换行、复制粘贴和保存状态反馈。接入每次游玩或软件重开后首次手动唤出时的优先展示，并为 AI 提供当前条目完整记录的读取入口。

  完成条件：两处界面操作同一份条目资料，重启后内容、换行和完成状态保留；首次展示和后续恢复符合设计，空状态可直接添加。保存失败保留编辑内容，不跨游戏写入，已完成待办仍可供 AI 完整读取。

  完成日期：2026-10-23。按本轮确认的交互实现游戏详情“记录”入口与伴侣共用编辑页；待办支持增删改、完成及恢复，完成项默认折叠且不自动删除；备忘录采用可选标题和纯文本正文。自动保存串行合并连续输入，中文组合完成后提交；失败保留当前软件运行期间的草稿并支持重试。双窗口通过原生通知刷新，修改与删除核对修订版本，冲突时由玩家选择最新内容或明确用草稿替换；被另一窗口删除的记录需明确另存，不自动恢复。继续沿用首次／后续唤出路由与窗口生命周期，说明见[游戏记录](GAME-RECORDS.md)。

  记录使用既有 `LocalData` 连接与独立的逐条存储，旧库事务升级到版本 2，通用资料接口与原有内容保留。条目删除级联清理记录、清空界面缓存与草稿，并拒绝迟到写回。原生及可信界面读取入口均返回全部保留待办、完整备忘录和完成状态；已完成项不被折叠视图排除。单条保存遵守实际传输容量，条目完整读取不新增总量上限，已验证超过 64 KiB 的完整结果。

  本机验证：完整构建、TypeScript／Vite 生产构建和 5 个受影响原生套件通过，共 99 项策略、36 项游戏库、78 项本机数据、34 项会话和 31 项窗口检查。真实 CEF 记录三阶段 40／13／10 项共 63 项通过，覆盖两个同名条目、双入口同步、中文组合输入、冲突决策、数据库锁定、草稿重开、重试、删除确认、完整读取、两次重启及移除后的缓存清理。游戏库原有 122 项界面与 7 项重启回归、伴侣窗口 61／10 项共 71 项回归通过；这些窗口检查跳过 0 项。七次宿主均正常退出、CEF 关闭完成、子进程无残留；已查看记录列表、编辑、冲突、失败及 390 宽度的实际 CEF 画面。

  证据：`out/verification/module07-build-final.log`、`module07-runtime-final.log`、`module07-ctest-final.log`、`module07-cef-final/`、`module07-library-regression/` 与 `module07-window-regression/`。可复现入口为 `scripts/verify-module07.ps1` 和 CTest 的 `local_data`。本轮采用自建程序及指定窗口路由，不代替真实游戏、物理快捷键、真正独占全屏、正常保护环境、多屏切换或性能验收；02 的验证边界保留，AI 服务与联网问答仍由 10／11 实施。

- [x] **08｜搜索与内置浏览器**

  范围：百度、谷歌、必应、哔哩哔哩与 YouTube 共用搜索入口；自动拼接已确认的游戏名，没有已确认游戏时只搜关键词。新搜索新建标签页，提供基础导航并按游戏保存与恢复标签页。所有条目共享内置浏览器的网站会话，允许网页跨站导航；不提供 URL 输入入口，拦截外部应用与文件下载，受控处理网页权限和新窗口。

  完成条件：真实网站搜索、网页阅读、标签切换与重启恢复可用，登录和过期按网站正常行为验证；共享登录与独立标签页互不混淆。被拦截操作保留当前页并说明原因，外部网页不能访问本机记录或 API 密钥，网络与网站限制有准确反馈。

  实施记录（2026-11-10）：在伴侣「搜索」中每次搜索另开标签，原页面继续保留。普通跨站链接留在当前标签；玩家主动打开的 HTTP(S) 新窗口作为独立标签，自动弹窗不打开。切离标签暂停媒体，返回保留页面及暂停位置。换游戏或重启后恢复各条目的网页地址、标题、顺序及选中项；进入搜索才打开恢复的选中页，不要求重启后精确回到滚动位置。

  攻略会话沿用 `LocalData` 的条目资料，移除条目时随之清理；网页继续共用 `cef/web/`。保存失败时保留打开的标签并提供重试。外网页面不获得宿主桥；标签使用 [CEF 152 生命周期](https://cef-builds.spotifycdn.com/docs/152.0/classCefLifeSpanHandler.html) 纳入宿主关闭流程。

  本机验证：`scripts/verify-module05.ps1 -Guides` 使用两份同名测试安装与独立 Profile，真实 CEF 两阶段 24／14 项通过，覆盖新标签、同页跨站、独立恢复、数据库锁定与重试、共享 Cookie、删除与过期操作拒绝。证据见 `out/verification/companion-layout-final-20261110-103534/guides/`。

  搜索布局改为扁平左栏；模式与最小化并入搜索行。双标签下，640 × 480 DIP 窗口的网页区实测为 566 × 356 DIP，400 × 330 DIP 下为 335 × 190 DIP。自建 DX11 目标的 69 项 CEF／覆盖检查和 71 项伴侣窗口回归均通过、无跳过，验证缩放到最终画面、拖动、模式切换、浮标锚点、页面恢复与下载拦截。截图及检查结果见 `out/verification/companion-layout-final-20261110-110423/`。

  实站自查（2026-11-10）：在隔离 CEF 中从伴侣搜索「Elden Ring Margit guide」，百度、谷歌、必应、哔哩哔哩、YouTube 均返回真实结果并各保留一个标签。退出并重开后恢复五个标签及选中的 B 站搜索页，点击视频结果在伴侣内另开详情并保留原结果页。B 站搜索页的登录表单可打开。重开首轮曾将被替换的本地导航误报为加载失败（`ERR_ABORTED`）；按 [CEF 152 加载回调](https://cef-builds.spotifycdn.com/docs/152.0/classCefLoadHandler.html) 区分正常取消后，使用原隔离资料重测恢复通过。结果见 `out/verification/module08-live-sites-20261110-111520/` 的 `save.json`、`restore-retest.json` 与 `public-site-read-confirmed.json`。

  待验收：万代南梦宫攻略的谷歌跳转样本未读到正文，同机 Windows 直接 HTTPS 请求该页也无法建立 TLS 连接；两次更换为 B 站目标的谷歌公开搜索未取得可点击的目标结果，未增加实站跨域通过记录。诊断见同目录 `public-cross-site-input.json`、`windows-http-comparison.json`、`public-cross-site-reachable.json` 与 `public-cross-site-bilibili.json`。

  用户实网验收收口（2026-12-01）：用户确认 B 站真实账号登录与跨条目共享、小黑盒实站读帖与跨站导航恢复等全流程已测试完毕且无问题，模块 08 正式勾选完成。

- [x] **09｜视频攻略与陪伴播放**

  范围：在内置浏览器中完善哔哩哔哩、YouTube 等实际视频流程，处理播放控制、音画同步、窗口内视频全屏与模式切换。接入离开视频页、收起或隐藏时暂停并保留进度，返回后手动继续；可见陪伴状态保持已有播放或暂停状态。

  完成条件：视频“全屏”只铺满伴侣窗口，窗口仍可调整；页面、窗口和游戏状态变化下的播放行为符合交互设计。隐藏主界面本身不错误暂停仍可见的伴侣视频，并记录媒体构建、网络和网站限制的验证边界。

  实施记录（2026-11-10）：按用户确认，08 登录验收暂缓期间先做 09。沿用网站播放器及 [CEF 152 全屏回调](https://cef-builds.spotifycdn.com/docs/152.0/classCefDisplayHandler.html)，只把当前网页的离屏绘制区域扩大到伴侣窗口，不改变游戏或桌面显示模式。全屏时隐藏导航和工具栏，窗口边缘仍可缩放；播放器全屏按钮或操作模式下对焦播放器按 Esc 可退出，恢复原网页。离开视频标签、收起、隐藏或切出游戏会退出全屏并暂停，回来保留当前页面的播放位置，由玩家手动继续。画面仍可见时切换陪伴模式或单独隐藏主界面，不改变播放状态。

  本机验证：默认运行版构建通过。隔离 CEF／自建 DX11 的 80 项检查全通过，验证全屏像素、缩放、原生 Esc、切标签、返回记录页、收起和隐藏；本地 H.264 解码 1280 × 720，AAC 解码为 48 kHz 双声道非零 PCM。宿主正常退出。复现入口为 `scripts/verify-module02.ps1 -Suite browser -H264AacFixture <本地MP4路径>`；证据见 `out/verification/module09-media-final-20261110-143713/browser/results/`。

  实站自查：B 站公开样本 `BV1hd4y1G7Xj` 用网站按钮验证了播放、暂停、进度跳转、进入与退出全屏，及切陪伴模式时持续播放。切出时在 3.105 秒暂停，切回仍在同一位置且未续播；自建游戏窗口退出也会暂停。音频解码计数持续增长；24 个视频帧时间戳与 [Chromium 播放时钟](https://web.dev/articles/requestvideoframecallback-rvfc)的最大差为 36 ms，未测扬声器与屏幕之间的实际延迟。证据见 `out/verification/module09-public-video-20261110-143654/` 和 `out/verification/module09-public-foreground-20261110-144030/`。

  用户实网与实机验收收口（2026-12-01）：用户确认伴侣内视频全屏、陪伴模式播放及真实游戏内视频攻略体验已全部测试完毕且无问题，模块 09 正式勾选完成。

- [ ] **10｜大模型 API 管理**

  范围：在主界面完成 DeepSeek、GLM、Qwen、Doubao 的配置新增、修改、删除与选择，按各家官方文档确定接入地址、模型和必要字段。接入 DPAPI 凭据保护，分别确认鉴权、文字与流式接口、联网工具和来源能力，不将基础接口兼容误作全部能力相同。

  完成条件：配置在重启后保留，密钥不进入外部网页或日志；未配置、无效配置、能力不支持和网络失败均有明确反馈。四家服务分别留下真实接入验证记录，缺少有效凭据或条件时保留未验证状态，不以模拟响应记作接入成功。

  实施记录（2026-11-26）：按本轮 `grill-with-docs` 共识与 [ADR 0010](adr/0010-provider-builtin-web-search-and-citation-gating.md) 完成开发，详见[大模型 API 管理说明](AI-MODELS.md)。采用扁平单层「模型配置」与专属 DPAPI「模型凭据」（`model.<id>`），SQLite 事务升级至版本 4（保留版本 0/1/2/3 数据）；主界面底部 Dock「模型配置」与 `Ctrl+K` 快捷命令面板均可进入，伴侣窗口仅开放只读查询。内置四家官方默认地址（含百炼北京／国际地域）与推荐支持联网模型快捷项，允许手填模型／接入点 ID（含豆包 `ep-...`）与合法 `https://` 自定义地址并提示协议边界；保存与测试解耦，改动关键连接字段自动重置为「未验证」，仅改名称或上下文上限保留原验证态；删除默认配置清空全局默认，不自动顺延到其他付费模型；测试连接通过原生 WinHTTP 系统自动代理发出极简真实联网探测请求（禁用重定向与 Cookie），经密钥脱敏后按四态分流并通过 `config_revision` 拒绝陈旧写回。

  本机与隔离 CEF 验证（2026-11-26）：TypeScript / Vite 生产构建与 CMake Release 完整原生构建通过；受影响原生 CTest 通过 `host_policy`（162 项）、`local_data`（99 项）、`ai_models`（51 项）、`game_library`（54 项）、`companion_windows`（31 项）与 `native_overlay_protocol`。真实 CEF 宿主经隔离 Profile 与本机回环 HTTP 测试服务运行两阶段共 78 项（45 / 33 项）通过，覆盖 UI 空态／表单／四态列表实图、四家真实 WinHTTP 请求头与载荷、DeepSeek 不支持内置联网分流、无效密钥脱敏、改名保态、换密重置、删除默认置空、跨重启恢复、保留凭据命名空间拒绝及零明文泄露；模块 03 四阶段 66 项数据回归与模块 07 三阶段 67 项记录回归全部通过，所有宿主实例均退出码 0、记录 `app.shutdown_complete` 且无子进程残留。证据见 `out/verification/module10-final-v2/`、`out/verification/module10-reg03-final/` 与 `out/verification/module10-reg07-v2/`，可复现入口为 `scripts/verify-module10.ps1` 与 CTest 的 `ai_models`。

  验收边界：以上隔离回环检查不计作四家真实服务商接入成功。2026-11-27 用户已在主界面使用真实 API 密钥完成必验服务商 **DeepSeek（`deepseek-flash`）** 实网探测验收（返回 9 条真实来源引用，`host.log` 记录 `models.test_finished code=200`）；GLM、Qwen、Doubao 三家因暂缺真实有效 API 密钥标为“条件具备时复测”。按不注水口径模块 10 保留未勾选 `[ ]`，不阻塞后续版本推进。

- [ ] **11｜统一 AI 问答与对话记录**

  范围：完成按游戏保存的多组对话、流式回复、组内切换服务商或模型及历史恢复；同一次提问综合模型知识、当前游戏全部待办与备忘录、当前组历史及联网资料，真实来源进入内置搜索页。接入历史摘要、完整请求容量检查，以及收起继续生成、切换后结果归原条目、退出保存中断内容和删除后拒绝迟到写入的规则。

  完成条件：四家服务均能通过同一入口完成带完整游戏记录的联网问答，问题、回答、来源及模型归属按组保留。检索失败、无可用资料、摘要失败或整理后仍超限时按既定规则停止并保留问题，不静默删减必需上下文、不降级或自动重试；后台完成不抢焦点，中断请求不自动续发。

  实施记录（2026-11-27）：按本轮 `grill-with-docs` 共识与 [ADR 0010](adr/0010-provider-builtin-web-search-and-citation-gating.md) 完成端到端实现，详见[统一 AI 问答说明](AI-CHAT.md)。SQLite 事务升级至版本 5（新增 `ai_conversations` 与 `ai_turns`，级联外键随条目清理，启动自动恢复遗留 `streaming` 为 `interrupted`）。原生 `AiChatService` 基于 WinHTTP + `WinHttpQueryDataAvailable` 实现四家官方内置联网 SSE 实时流式问答与非联网按需摘要；落实来源门控缓冲、0 来源/检索报错/门控前中断丢弃未核验文本、门控后中断保留已核验片段、完整待办（含已完成）与备忘录及显示名/来源原名双注入、`records_too_large` 预检、保留最近 2–4 轮原文的按需摘要与摘要失败保旧态、单组串行/跨组跨游戏并行、在途快照隔离及条目移除/整机退出即时取消。伴侣窗口「AI」页实现多组对话切换/重命名/删除、模型切换、零 HTML 安全 Markdown、默认折叠思考过程、可信来源点击跳转「搜索」新开攻略标签、失败/中断原地重试与编辑重问及陪伴模式隐藏交互控件；主界面游戏详情右栏新增「记录 / AI 历史」分段切换，提供只读实时回看、单组确认删除（联动中断伴侣生成）与点击复制来源链接。

  本机与隔离 CEF 验证（2026-11-27）：TypeScript / Vite 生产构建与 CMake Release 完整构建通过；受影响原生 CTest 共 485 项全通过，包含 `host_policy`（176 项）、`local_data`（109 项，含 v4→v5 升级与级联恢复）、`ai_models`（51 项）、`ai_chat`（64 项，覆盖四家流式与摘要载荷、来源门控、零来源丢弃、密钥脱敏、按需摘要与失败保旧态、超容拦截、并发与删配置快照完成）、`game_library`（54 项）与 `companion_windows`（31 项）。真实 CEF + 本机回环 WinHTTP SSE 两阶段共 38 项（24 / 14 项）通过，已核对 `companion-ai.png` 与 `theater-ai-history.png` 实图；同步通过模块 10（78 项）、模块 03（66 项）与模块 07（67 项）真实 CEF 全量回归，所有宿主实例均退出码 0、记录 `app.shutdown_complete` 且无子进程残留。可复现入口为 `scripts/verify-module11.ps1` 与 CTest 的 `ai_chat`。

  2026-11-27 补充优化（[ADR 0011](adr/0011-allow-uninvoked-context-answers-and-realtime-streaming.md)）：放开模型基于游戏上下文（待办／备忘录／历史）未调用联网工具时的自主直答（标「未联网」并提供「联网重答」单轮强制联网重试，保持联网检索报错与已联网零来源拦截不变），并将流式输出由来源后置缓冲改为实时流式；同步将伴侣窗口默认尺寸提升至 `960 × 640 DIP`（自动迁移旧版 v1 默认 `640 × 480`）并在搜索工具栏新增 `60%–150%` 扁平快捷缩放控件。补全单测与实图验证后，`scripts/verify-module11.ps1` 共 44 项（30 / 14 项）与 8 个非 GUI 原生 CTest 套件全部通过。

  验收边界：以上隔离回环 SSE 验证不计作四家真实服务商 API 实网问答通过。2026-12-01 用户已完成必验服务商 **DeepSeek** 的实网多轮问答、长对话摘要、来源引用点击跳转与多模态截图提问全流程实测且均无问题；GLM、Qwen、Doubao 三家因暂缺真实 API 密钥标为“条件具备时复测”。按不注水口径模块 11 保留未勾选 `[ ]`，不阻塞后续版本推进。

- [x] **12｜整体验证、游戏适配与安装交付（`v1.0` 收口）**

  范围：联调前述全部模块（含小黑盒网页搜索来源、兼容阶段 1 与截图提问），覆盖从导入、启动、首次查看记录，到搜索、视频、AI 问答／截图提问、陪伴、收起和重开的完整流程；检查跨游戏隔离、移除条目清空资料（含 `ai-attachments`）、共享会话保留和后台任务清理。按文末技术特征矩阵记录真实游戏兼容情况，测量不同状态下的内存、CPU/GPU、游戏帧时间与响应，完成依赖分发与 Windows 11 安装交付。

  安装交付方案（见 [ADR 0013](adr/0013-inno-setup-user-scope-installer.md)）：采用 **Inno Setup 用户级安装程序**（产出 `XinGameMate-Setup-x64.exe`，默认安装到 `%LOCALAPPDATA%\Programs\XinGameMate`，无需 UAC 提权，避免 MSIX 虚拟化与 Vulkan Layer 冲突，支持原地覆盖升级；卸载默认保留 `%LOCALAPPDATA%\XinGameMate\` 用户资料并提供可选勾选彻底清空），同步产出一份便携免安装 ZIP；无商业代码签名证书时如实注明 SmartScreen 提示边界。

  完成条件：逐项对应软件设计第 6 节与文末验收矩阵，留下构建、自动检查、真实网站、真实游戏和性能证据及各自未验证项；完成独立 Windows 11 安装、首次启动、覆盖升级、卸载数据保留／清空及重启恢复检查，不要求另装覆盖平台客户端。

  实施与自查记录（2026-11-28，详见 [v1.0 发布与验收报告](RELEASE-V1.0.md)）：
  - **版本元数据、合规与安全生命周期**：全工程版本号升至 `1.0.0-rc.1`，为 `XinGameMate.exe`、`XinGameMate.dll`、`XinGameMate.Overlay.dll` 统一写入 Windows `VS_VERSION_INFO`（`Xin GameMate` / `Xinlindeyu`），补齐 `licenses/Vulkan-Headers.txt`，主界面「设置 → 关于」新增 CEF 内核版本显示及「查看开源许可」「打开日志目录」只读入口（伴侣窗口 `403` 拒绝）；新增 `XinGameMate.GracefulQuit` 优雅退出消息、`Local\XinGameMate.Instance` 非测试实例互斥与 `--gamemate-cleanup-vulkan` 卸载精准清理（不伤第三方 Vulkan 层），并同步修复 `game_library.cpp` `Identity()` 对受保护系统路径抛异常中断 `GameSessions::Refresh()` 的隐患及 3 处旧脚本 SQLite v5 断言。
  - **全量构建、回归与性能基线**：默认目录 `out/build/windows-x64` Release 全量编译通过（静态 `/MT` 零 VC++ 运行库依赖）；10 个非前台原生 CTest 套件 100% 通过（含新增 `vulkan_cleanup` 21 项与 `game_sessions` 35 项），真实 CEF 端到端通过模块 02 Vulkan 配置、03（66 项）、07（67 项）、10（78 项）、11 含小黑盒与截图提问（66 项）及全链路深度审计（39 项）。自动化性能基线（`scripts/benchmark-module12.ps1`，Ryzen 7 9700X / RX 9070 XT / Win11 26H2）实测稳态空闲 CPU `0.58%`、悬浮入口 `0.73%`、展开／收起 `33~41 ms` / `14~16 ms`，DX11/DX12 1080p 硬件合成悬浮入口帧时间增量 `+0.12~0.14 ms`（P99 `+0.28 ms`）、展开态 `+0.25~0.38 ms`、1080p 纯净抓帧 `4.4~10.9 ms`（Max `14.0 ms`）。
  - **Inno Setup 安装程序与便携 ZIP 打包验证**：通过 `scripts/package-release.ps1` 产出 `out/packages/XinGameMate-Setup-1.0.0-rc.1-x64.exe`（134.95 MB）、`out/packages/XinGameMate-1.0.0-rc.1-portable-x64.zip`（186.00 MB）与 `SHA256SUMS.txt`；`scripts/verify-installer.ps1` 在 `%TEMP%` 完全隔离环境下 28/28 项全通过（覆盖 SHA-256、便携启动与 `GracefulQuit`、静默安装、运行中覆盖升级保数据、`Overlay.dll` 占锁拒绝、保留资料卸载精准剥离 `xin_gamemate_owned`、`/PURGEDATA` 彻底清空卸载，并核对本机正式 `%LOCALAPPDATA%\XinGameMate\` 与 `HKCU` Vulkan 注册表零污染）。
  - **用户实机验收收口（2026-12-01）**：用户确认完整游玩流程、安装／覆盖升级／卸载与便携版交付已测试完毕且无问题，模块 12 正式勾选完成（已持续迭代发布 `v1.0.0`、`v1.1.0` 与 [`v1.2.0`](RELEASE-V1.2.0.md)）。

## 分里程碑开发待办（2026-12-01 更新）

目标：已完成 `v1.0.0` 正式发布、`v1.1.0` 权限诊断与按需管理员模式／热键协同／TSF 第三方输入法兼容，以及 `v1.2.0` 竖屏比例化伴侣与默认移动端网页视图；后续按 `v1.3.0` / `v1.4.0` 推进全架构老图形后端、自动伴侣兼容判别与多游戏平台扩展。坚持“游戏内原生绘制、不要求改无边框、不绕过反作弊／保护机制、不接入逆向私有签名爬虫、不含模拟器”的既有红线。

客观红线：启用严格内核级反作弊或强制签名 DLL 校验的联机游戏（如部分 EAC、BattlEye、Vanguard、EA Anticheat 等受保护进程）可能拒绝未签名覆盖组件；本软件**不**绕过反作弊或要求关闭保护，此类游戏仅在主界面「伴侣接入状态」中如实展示原因与诊断信息。

### `v1.0` 收口阶段（按 1 → 4 顺序执行）

- [x] **v1.0-1｜小黑盒网页搜索来源**

  目标：将「小黑盒」作为正规网页**搜索来源**接入伴侣「搜索」下拉框，满足游戏内快捷检索小黑盒社区攻略与评论区的诉求。

  范围：
  - 在 `SearchUrl` 与伴侣搜索来源下拉框新增 `xiaoheihe`（「小黑盒」），映射实测官方免登录搜索页 `https://www.xiaoheihe.cn/app/search/list?q=<URL编码关键词>`，直接由内置 CEF 浏览器渲染，不接入受 `hkey` 签名保护的非官方私有接口。
  - 复用现有自动拼游戏名、多标签页、前进／后退、网页缩放（`60%–150%`）、重启恢复与跨游戏共享**网页登录状态**（遇站内人机验证或登录提示由玩家在内置网页正常操作）。
  - 同步补充原生策略单测与真实 CEF 搜索链路验证，并将实站读帖／评论纳入下方人工验收矩阵。

  完成日期：2026-11-27。已完成 `native/policy.h`（`IsSearchSource`）、`native/web_client.cpp`（`SearchUrl("xiaoheihe", ...)`）、`ui/src/CompanionBrowser.tsx`（下拉框「小黑盒」）与领域词汇 [GLOSSARY.md](../GLOSSARY.md) 更新。本机构建与验证：React / TypeScript 生产构建、`XinGameMate.dll` 与全部 7 个非 GUI 原生 CTest 套件（`host_policy`、`game_library`、`local_data`、`native_overlay_protocol`、`companion_windows`、`ai_models`、`ai_chat`）100% 通过；真实 CEF 双重启验证 `scripts/verify-module11.ps1` 共 47 项（33 / 14 项）全通过，覆盖下拉单行显示、非法论坛 ID 400 拒绝、自动拼接游戏名打开 `https://www.xiaoheihe.cn/app/search/list?q=...` 新标签页、SQLite `browser.guide-session` 持久化与正常退出无子进程残留，并已查看 `companion-search-xiaoheihe.png` 实图。证据：`out/verification/v10-step1-xiaoheihe-cef-20261127-164833/`。验收边界：因当前运行中的游戏占用未改动的 `XinGameMate.Overlay.dll`，本次未重链覆盖 DLL；实站点击帖子过验证／登录后的正文与评论区体验保留于下方人工验收矩阵由用户实测。

- [x] **v1.0-2｜兼容阶段 1：DX12 通用晚接入、多覆盖层共存与 Agility SDK 兼容**

  目标：解决以《Slay the Spire 2》（Godot 4.5 x64 D3D12）为代表的已创建 DX12 交换链晚接入不出图问题，并补强现代 DX12 游戏覆盖稳定性与诊断可见性。

  范围：
  - 补强 DX12 晚接入呈现队列识别（除 `Present` 调用栈同步观察外，评估结合当前后缓冲区 `ResourceBarrier`／呈现调用关联识别，保持不盲猜无关队列边界）。
  - 补齐 `IDXGIFactory2::CreateSwapChainForComposition`（DirectComposition 交换链）与 Steam 覆盖层（`gameoverlayrenderer64.dll`）等前置覆盖层共存时的挂钩兼容。
  - 兼容自带 DirectX 12 Agility SDK（`D3D12Core.dll`，如《PRAGMATA》《生化危机 Requiem》等）的游戏队列 vtable 探测。
  - 在 `OverlaySession::Stop()` 及等待态关键指标变化时落盘最终诊断快照（`api`、`present_calls`、`presents`、`queue_source`、`queue_pending`、`render_error`），消除长加载后日志停留在初始快照的盲区。

  完成日期：2026-11-27。已完成 `native/overlay_hook_utils.h`、`native/overlay_hook.cpp`、`native/overlay_renderer.h`、`native/overlay_renderer.cpp`、`native/overlay_protocol.h`、`native/overlay_session.h` 与 `native/overlay_session.cpp` 升级：
  - **多 vtable 槽位分派与前置覆盖层热补丁共存**：取消硬编码双槽位限制，改为 8 槽位去重分派，覆盖 DX11／DX12 下 `CreateSwapChain`、`CreateSwapChainForHwnd`、`CreateSwapChainForComposition` 及 `CreateDXGIFactory2` 现代工厂；当目标入口已被 Steam `gameoverlayrenderer64.dll` 等前置覆盖层以 `EB F9` 热补丁挂钩导致 `MH_ERROR_UNSUPPORTED_FUNCTION` 时，安全沿跳转链（`EB` / `E9` / `FF 25`）落桩串联而非破坏原挂钩；同步支持子窗口视口（`GetAncestor(..., GA_ROOT)`）与无 `OutputWindow` 的 DirectComposition 交换链（含实测修正 Windows 11 下 `GetDesc` 返回空 `OutputWindow` 的路径）。
  - **DX12 后缓冲区精确 Barrier 队列溯源（`queue_source = 3`）与 Agility SDK 动态探测**：保留 `queue_source = 1/2` 既有边界，新增同时挂钩传统 `ID3D12GraphicsCommandList::ResourceBarrier`（`-> PRESENT`）与 Enhanced Barriers `ID3D12GraphicsCommandList7::Barrier`（`-> LAYOUT_PRESENT`），按当前后缓冲区精确 COM 指针与同设备校验确认唯一 Direct 队列（遇多队列冲突标为歧义拒绝猜测，永不 `AddRef` 后缓冲区）；在 `Present` / `RememberQueue` 首次见到新 `ID3D12Device` vtable（含通过 `ID3D12SDKConfiguration1::CreateDeviceFactory` 加载应用本地 `D3D12Core.dll` 的 Agility SDK 游戏）时按需补挂该设备的队列与命令列表钩子，并用 `ProbeScope` 隔离探针与 `D3D11On12` 内部自调用。
  - **诊断快照落盘**：`OverlaySession::LogState` 完整记录 `api`、`present_calls`、`presents`、`queue_source`、`queue_pending`、`render_error`；`OverlaySession::Stop()` 结束前写入 `overlay.stopped` 最终快照；等待态指标变化时动态刷新阶段说明并写入 `overlay.waiting_updated`。

  本机与硬件 DX12 验证：在独立构建目录 `out/build/v10-compat1` 完成全量 Release 构建（含 `XinGameMate.Overlay.dll`、`XinGameMate.dll`、`XinGameMate.exe` 与全部测试目标）；CTest 8 个非交互桌面套件 100% 通过——`host_policy`（187 项）、`game_library`（54 项）、`local_data`（109 项）、`native_overlay_protocol`（22 项，含真实可执行页 `EB F9` / `E9` / `FF 25` 跳转链解析）、新增真实硬件 DX12 合约套件 `native_overlay_dx12_hooks`（46 项，覆盖真实 `XinGameMate.Overlay.dll` + D3D12 Debug Layer 零报错下的传统 `ResourceBarrier` 与 Enhanced Barriers `queue_source = 3`、忽略无关队列、`CreateSwapChainForComposition`、子窗口交换链、无关窗口隔离与干净卸载）、`companion_windows`（37 项）、`ai_models`（51 项）与 `ai_chat`（71 项）；真实 CEF 双重启 `scripts/verify-module11.ps1 -BuildDirectory out/build/v10-compat1` 共 47 项（33 / 14 项）全通过，正常退出无子进程残留。证据：`out/verification/v10-step2-compat1-20261127-170843/`。验收边界：需交互桌面焦点的完整像素回读套件 `native_overlay`、`vulkan_loader_*` 及真实游戏《Slay the Spire 2》与 Steam 覆盖层共存实测留待用户在桌面环境验收（见下方矩阵）。

- [x] **v1.0-3｜截图提问（Screenshot Question）**

  目标：按 [ADR 0012](adr/0012-screenshot-question-capture-storage-and-window.md) 实现“截取纯净游戏画面 / 粘贴截图 → 预览或裁剪 → 补充问题 → 主动发送”的多模态 AI 攻略问答，覆盖单轮最多 5 张图与不失忆的追问体验。

  范围：
  - **纯净抓帧与交互**：伴侣 AI 输入区提供「截取游戏画面」按钮（覆盖层在 DX11 / DX12 / Vulkan `Present` 绘制伴侣之前回读纯净后缓冲区；桌面模式回退抓取目标游戏窗口客户区），同时支持输入框 `Ctrl+V` 粘贴剪贴板图片；单轮最多 5 张，逐张支持放大预览、一键采用全图或框选局部裁剪与删除，须玩家手动发送；不新增第三组全局快捷键，不提供任意本地文件选择器。
  - **独立附件存储与清理**：未发送草稿仅暂存于当前运行期内存／临时区，退出软件不持久化；发送后压缩为可控体积 JPEG（长边上限 1920px）存入 `%LOCALAPPDATA%\XinGameMate\ai-attachments\<game_id>\`，SQLite 升级并在 `ai_turns` 保存附件元信息 JSON；伴侣与主界面只读「AI 历史」均可回看，失败原地重试免重截；删除单组对话或移除游戏条目连带彻底删除对应文件。
  - **五图有界滑窗与四家多模态适配**：单次请求总图片上限 5 张（优先包含当前轮新附 1–5 张，剩余配额按时间倒序自动附带仍在最近原文窗口内的历史轮次截图，摘要轮次不再带旧图）；保持扁平单层**模型配置**不变，为 GLM / Qwen 补齐视觉推荐预设，原生 `AiChatService` 适配 DeepSeek / Doubao `input_image`、GLM `image_url` 与 Qwen `multimodal-generation` 流式端点；本轮带新图但所选模型不支持视觉时严格报错并保留草稿、绝不静默丢图，中途切换纯文本模型做纯文字追问时自动跳过历史旧图并轻提示。

  完成日期：2026-11-27。已完成 `native/ai_attachments.h/.cpp`、`native/overlay_protocol.h`（升级至 `kProtocol = 7` 与按需 `CaptureFrame` 临时映射，支持 BGRA8 / RGBA8 / R10G10B10A2 / RGBA16F HDR 转换与长边 `1920px` 缩放）、`native/overlay_renderer.h/.cpp`（DX11 / D3D11On12 绘制伴侣前纯净后缓冲区回读）、`native/overlay_vulkan.cpp`（按能力请求 `VK_IMAGE_USAGE_TRANSFER_SRC_BIT` 并在渲染通道前纯净拷贝回读）、`native/overlay_session.h/.cpp`（覆盖层优先 + 桌面 `PrintWindow`/`BitBlt` 自动回退）、`native/local_data.h/.cpp`（SQLite 升级至版本 6，新增 `attachments_json` 与 `skipped_history_images`，`RemoveConversation` 与 `GameLibrary::Remove` 同步删除独立 JPEG 文件与目录）、`native/ai_models.cpp`（GLM 补齐 `glm-4.5v`/`glm-4v-plus`，Qwen 补齐 `qwen-vl-max`/`qwen-vl-plus`）、`native/ai_chat.h/.cpp`（四家多模态载荷、Qwen 带图自动切换 `multimodal-generation` 流式端点与数组 SSE 解析、五图有界滑窗与 `vision_unsupported` 分流）、`native/policy.h` / `native/shell_app.h/.cpp`（`assets/ai-drafts/` 内存临时资源与 `assets/ai-attachments/` 受控本地资源，维持 `img-src 'self'` 严格 CSP 与主界面 `403` 隔离）及前端 `ui/src/host.ts` / `CompanionAi.tsx` / `TheaterAiHistory.tsx` / `styles.css`（截图按钮、`Ctrl+V` 贴图、预览与拖拽裁剪弹窗、最多 5 张草稿托盘、失败保留草稿与就地重试、伴侣与主界面只读大图灯箱、纯文本追问轻提示与陪伴模式自动隐藏）。

  本机与隔离 CEF 验证：在独立构建目录 `out/build/v10-screenshot` 完成全量 Release 与 TypeScript/Vite 构建；CTest 全部 8 个非交互桌面套件 100% 通过——`host_policy`（201 项）、`game_library`（54 项）、`local_data`（119 项，含 WIC 编码/裁剪、v1–v5→v6 迁移、删对话清文件与删条目递归清目录）、`native_overlay_protocol`（27 项，含四格式抓帧转换与 4K→1920 缩放）、`native_overlay_dx12_hooks`（51 项，真实 D3D12 + Debug Layer）、`companion_windows`（37 项）、`ai_models`（53 项）与 `ai_chat`（84 项，含四家多模态载荷、Qwen `multimodal-generation` 数组 SSE 解析、五图滑窗配额、`vision_unsupported` 硬拦截 vs 纯文字追问跳旧图重发与就地重试复用持久化截图）。真实 CEF + WinHTTP SSE 回环双重启 `scripts/verify-module11.ps1 -BuildDirectory out/build/v10-screenshot` 共 **66 项（46 / 20 项）** 全通过并正常退出无子进程残留，已核对 `companion-ai-crop-modal.png`、`companion-ai-screenshots.png`、`theater-ai-screenshots.png` 实图。证据：`out/verification/v10-step3-screenshot-20261127-173818/`。验收边界：四家真实 API 密钥多模态识图与真实 DX11 / DX12 / Vulkan 游戏纯净抓帧保留于下方人工验收矩阵由用户实测。

- [x] **v1.0-4｜模块 12：整体验证、游戏适配与安装交付**（2026-11-28 完成发布交付，2026-12-01 用户确认全流程与安装／升级／卸载实机测试无问题，正式勾选完成；详见 [v1.0 发布说明](RELEASE-V1.0.md) 与 [ADR 0013](adr/0013-inno-setup-user-scope-installer.md)）

### `v1.1.0` 阶段（已完成）

- [x] **权限诊断、按需管理员模式、游戏内热键协同与 TSF／第三方输入法兼容**（2026-11-28 发布，详见 [v1.1.0 发布说明](RELEASE-V1.1.0.md) 与 [ADR 0015](adr/0015-privilege-mismatch-and-opt-in-elevation.md)）

### `v1.2.0` 阶段（已完成）

- [x] **竖屏比例化伴侣窗口、目标窗 DPI 基准、双向缩放光标与默认移动端网页视图**（2026-11-30 发布，详见 [v1.2.0 发布说明](RELEASE-V1.2.0.md) 与 [ADR 0016](adr/0016-portrait-proportional-companion-and-mobile-web-view.md)）

### `v1.3.0` 阶段（已完成开发与自动化验收，待真实 32 位／OpenGL／D3D9 游戏实测）

- [x] **兼容阶段 2｜内置浏览器默认桌面版持久视图、32 位（x86）覆盖、Direct3D 9 / OpenGL 后端、Vulkan 首次引导与自动伴侣兼容状态判别**

  目标：按 [ADR 0018](adr/0018-default-desktop-web-view-and-sticky-preference.md) 与 [ADR 0017](adr/0017-x86-overlay-helper-and-legacy-backends.md)，先将内置攻略浏览器改为默认桌面版且持久记住玩家手切视图模式，再补齐 `D3D9 / D3D11 / OpenGL × (x64 + x86)`（连同现有 x64 `DX12 + Vulkan`）完整实用原生覆盖矩阵，解决《Raging Loop》《BattleBlock Theater》及各类 32 位／OpenGL／老 DX9 正规 Steam 游戏；同步消除首次进入 Vulkan 游戏的 8 秒静默黑洞，并将主界面与游戏详情的`伴侣兼容状态`由静态写死升级为基于真实运行观测的自动判别。

  范围：
  - **内置浏览器默认桌面版视图与全软件持久偏好（[ADR 0018](adr/0018-default-desktop-web-view-and-sticky-preference.md)，首步优先落地）**：默认采用桌面版（电脑端）视图；玩家手动切换移动版／桌面版后以`软件共享资料`持久保存，关闭全部标签页、发起新搜索、从 AI 来源跳转、切换游戏、退出游戏或重启软件均保持玩家最后手切状态；0 个标签页时工具栏切换按钮同样可点击，多标签页采用统一视图模式（当前标签立即刷新、后台标签切过去时同步到新模式，移动→桌面继续做 `m.*` 域名规范化）；从 `v1.2.0` 升级后按新默认桌面版初始化该偏好，并随 `v1.3.0` 同步更新 `README.md` / `README_EN.md` / `docs/COMPANION-WINDOW.md` 说明。
  - **x86 跨架构覆盖与内置辅助程序**：宿主维持纯 x64，随主包同目录内置轻量短生命周期辅助程序 `XinGameMate.OverlayHelper.x86.exe` 与 `XinGameMate.Overlay.x86.dll`（无需用户单独安装、无快捷方式、不常驻后台，接入 32 位目标并核验身份后立即退出）；对共享内存协议 [overlay_protocol.h](../native/overlay_protocol.h) 补齐 x86 / x64 编译期尺寸与字段偏移 `static_assert`；更新 `installer/XinGameMate.iss` 的 `EnsureFilesUnlocked` 同时检查 x64 与 x86 覆盖 DLL 占锁。暂不为极罕见的 32 位 Vulkan 单独维护 `WOW6432Node` 注册表与清单。
  - **Direct3D 9 原生覆盖后端（x64 / x86）**：挂钩 `d3d9.dll` `Present` / `PresentEx` / `Reset` / `ResetEx`，实现设备状态保护、资源重建、透明度、双向缩放与软件光标、原生中文输入法候选框渲染及绘制前纯净抓帧（用于`截图提问`，失败回退窗口抓图），并与 DXGI / Vulkan 通过线程局部呈现守卫安全共存。
  - **OpenGL 原生覆盖后端（x64 / x86）**：挂钩 `opengl32.dll` `wglSwapBuffers`，兼容 Core / Compatibility Profile，实现上下文状态保护、透明度、双向缩放与软件光标、原生中文输入法候选框渲染及绘制前 `glReadPixels` 纯净抓帧（翻转 Y 轴，失败回退窗口抓图），不再依赖显卡驱动转接 DXGI，并与 DXGI / Vulkan 安全共存。
  - **Vulkan 首次识别引导优化**：继续严守 [ADR 0008](adr/0008-scoped-vulkan-loader-layer.md) 定向按程序启用策略，不扫描全目录也不注册全局隐式层；当确认已导入进程加载 `vulkan-1.dll`、未预加载伴侣 Layer、配置刚写就且无 DXGI 呈现时，尽快转入明确「待重开游戏生效」状态，单进程最多发送一次不抢焦点的系统托盘提醒并在主界面卡片／详情给出清晰专属文案。
  - **自动判别`伴侣兼容状态`**：取代 [shell_app.cpp](../native/shell_app.cpp) 中写死的 `"unverified"`，按`游戏条目`将真实本机观测结果持久化至`条目资料`（移除条目一并清空，升级至 `v1.3.0` 后既有条目从「待验证」起步，不提供手工伪造开关）：
    - 成功完成覆盖首帧呈现（`presents > 0` 且无渲染错误）自动更新为 **`已验证可用`**，并持久化记录观测到的图形接口、架构、是否经由`管理员模式`、验证日期与伴侣版本；
    - `权限不匹配`、Vulkan 首次未重开、加载超时等可恢复／瞬态故障绝不改标「不支持」（也不冲掉已有「已验证可用」）；仅在命中确定性不可兼容障碍（不支持的架构／32 位 Vulkan，或明确非权限不足导致的强反作弊／`进程受保护`拒绝接入）时才自动标为红色 **`不支持`** 并写明原因与观测版本；
    - 永不锁死伴侣入口：伴侣升级至更高版本后，旧版本产生的「不支持」自动回退为「待验证」重新验证；任何时候再次出图成功立刻刷新为「已验证可用」。

  完成日期：2026-12-01（详见 [v1.3.0 发布说明](RELEASE-V1.3.0.md)）。已完成全部代码实现、双架构构建、端到端验证与安装包交付：
  - **双架构构建与原生 CTest**：`windows-x86` Release（3/3 通过：`native_overlay_protocol_x86`、`native_overlay_d3d9_hooks_x86`、`native_overlay_opengl_hooks_x86`）与 `windows-x64` Release + `tsc --noEmit` / `vite build`（14/14 非前台套件全通过，含新增兼容状态自动判别单测、`native_overlay_d3d9_hooks`、`native_overlay_opengl_hooks` 及真实 64 位宿主跨进程注入 32 位 D3D9 / OpenGL 目标并回读绘制前纯净帧的 34 项 `native_overlay_x86_helper_e2e`）。
  - **真实 CEF 端到端与自动更新回归**：隔离双重启 CEF 校验 16/16 全通过（验证 `v1.3.0`、0 标签默认桌面版与切移动版、关全标签保持移动版、SQLite `guideWebViewMode=mobile` 重启恢复、`compatibility.status` 前端写拒 400、旧版 `unsupported` 跨版本自动回退 `unverified` 及主界面三态角标实时渲染）；`tests/smoke-updater.mjs` 22/22 全通过。
  - **界面与原生双主题同步升级**：完成「曜石流光策展画布」全面视觉交互升级（样式按领域拆分至 `ui/src/styles/`，抽出通用组件至 `ui/src/UiPrimitives.tsx`），同步升级覆盖协议至 `v11` 实现 Win32 宿主窗口背景／DWM 边框与游戏内原生 GDI 中文输入法候选框深浅双主题实时同步，并完成全量双架构重编与自动化回归（x86 3/3、x64 非前台 14/14、`tests/smoke-updater.mjs` 22/22）。
  - **安装包与便携 ZIP 交付验证**：`scripts/package-release.ps1` 产出 `XinGameMate-Setup-1.3.0-x64.exe`（135.14 MB）、`XinGameMate-1.3.0-portable-x64.zip`（186.18 MB）与 `SHA256SUMS.txt`（全部 5 个可执行/DLL 携带 `1.3.0` `VS_VERSION_INFO`）；同步加固 `installer/XinGameMate.iss` 的 `/NOREGISTRY` 隔离边界并在 `scripts/verify-installer.ps1` 取得 37/37 全通过（含 x64 与 x86 覆盖 DLL 双占锁拒绝升级及真实数据、Vulkan 注册表、卸载注册表与开始菜单快捷方式四项零污染校验）。验收边界：真实 32 位／OpenGL／Direct3D 9 游戏（如《Raging Loop》等）现场游玩保留于下方矩阵由用户实机验收。

### `v1.4.0` 阶段（后续扩展）

- [ ] **兼容阶段 3｜多平台游戏来源扩展（Epic / Ubisoft Connect / EA App）**

  目标：将主界面游戏库与实际游戏进程识别从 Steam / 手动添加扩展至 Epic Games、Ubisoft Connect 与 EA App 正规 PC 游戏（不含模拟器）。

  范围：
  - 扩展 `游戏来源（Game Source）` 枚举与主界面来源筛选／导入流程，支持读取 Epic Games Launcher、Ubisoft Connect、EA App 的本机安装清单／注册表并获取封面与条目显示名称。
  - 按各平台正规 URI／启动入口发起启动请求，保持“启动请求 ≠ 实际游戏运行”与同名多平台安装的 `条目资料` 严格隔离。
  - 将 Epic / Ubisoft / EA 客户端、更新器与中间启动器进程纳入 `IsPlatformProgram` 与启动器过滤规则，确保只追踪并接入 `实际游戏进程`。

## 用户人工实网与实机验收矩阵

以下真实环境验收与上述开发交付进度拆层跟踪，严守“自动化回环／自建图形目标不替代真实环境验收”原则；暂缺外部 Key 的项如实标为条件具备时复测，不注水也不阻塞版本推进。

### 1. 外部网站会话与播放（对应模块 08 / 09 / v1.0-1）

| 验收项 | `v1.0` 基线 | 当前状态 | 说明与边界 |
| :--- | :--- | :--- | :--- |
| B 站公开播放与伴侣内全屏 | 必验 | **已通过**（2026-11-10 自查，2026-12-01 用户确认） | 播放、窗口内全屏、切页暂停与陪伴模式均正常 |
| B 站真实账号登录、跨游戏共享与重启恢复 | 必验 | **已通过**（2026-12-01 用户实测） | 模块 08 实网验收完毕，登录态跨条目共享与恢复无问题 |
| 小黑盒站内搜索、读帖正文与评论区 | 必验 | **已通过**（2026-12-01 用户实测） | 模块 08 实网验收完毕，搜索、读帖与评论体验无问题 |
| YouTube 伴侣内实际播放与全屏 | 条件满足时补测 | **已通过**（2026-12-01 用户实测） | 模块 09 验收完毕，播放与伴侣内全屏无问题 |
| 公开跨站链接样本 | 条件满足时补测 | **已通过**（2026-12-01 用户实测） | 模块 08 跨站导航与标签恢复验收完毕 |

### 2. 四家大模型实网验收（对应模块 10 / 11 / v1.0-3）

| 服务商 | 隔离回环自查 | 模型探测实网（10） | 多轮问答／摘要／来源跳转（11） | 截图提问多模态（v1.0-3） | `v1.0` 基线 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **DeepSeek**（`deepseek-flash` 等） | 通过 | **已通过**（2026-11-27，9 条真实来源） | **已通过**（2026-12-01 用户实测） | **已通过**（2026-12-01 用户实测） | **`v1.0` 必验（已达标）** |
| **GLM**（智谱 BigModel） | 通过 | 暂缺真实 Key | 暂缺真实 Key | 暂缺真实 Key | 条件具备时复测 |
| **Qwen**（阿里云百炼） | 通过 | 暂缺真实 Key | 暂缺真实 Key | 暂缺真实 Key | 条件具备时复测 |
| **Doubao**（火山方舟） | 通过 | 暂缺真实 Key | 暂缺真实 Key | 暂缺真实 Key | 条件具备时复测 |

### 3. 本机真实游戏技术特征回归矩阵（对应模块 02 / 兼容阶段 1–2 / 12）

原定 6 款重点游戏（《博德之门 3》《艾尔登法环》《极限竞速：地平线 6》《死亡搁浅 2》《赛博朋克 2077》《潜水员戴夫》）继续保留作产品级代表定位；执行与回归以本机真实已安装样本按技术特征验收：

| 图形后端 × 架构 | 代表本机样本 | 启动器／覆盖共存与显示模式重点 | 目标里程碑 | 当前状态 |
| :--- | :--- | :--- | :--- | :--- |
| **DX11 × x64** | 《Muse Dash》等 | Steam 覆盖、中文候选、操作／陪伴、截图提问与输入交还 | `v1.0` 必验 | **用户实测通过**（2026-12-01） |
| **DX12 × x64（常规）** | 《Kingdom Rush Vengeance》等 | Steam 启动与覆盖共存、启动期长加载、全流程 | `v1.0` 必验 | **用户实测通过**（2026-12-01） |
| **DX12 × x64（晚接入 / Agility SDK）** | 《Slay the Spire 2》（Godot 4.5 D3D12）等 | 已创建交换链晚接入、Steam 覆盖层共存、独占全屏 | `v1.0` 必验 | **用户实测通过**（2026-11-27 / 2026-12-01） |
| **Vulkan × x64** | 本机真实 Vulkan 游戏 | 定向 `LoaderSettings` 首次启用重开、启动器交接 | `v1.0` 必验 | **用户实测通过**（2026-12-01） |
| **x86 / OpenGL / D3D9** | 《Raging Loop》（x86）等 | 32 位内置辅助接入、OpenGL / D3D9 原生绘制与纯净抓帧 | `v1.3.0` | **已实现并通过跨架构自动化验证**（2026-12-01），待用户真实游戏实测 |

### 4. 独立 Windows 11 安装、升级与卸载验收（对应模块 12 / ADR 0013）

| 验收项 | `v1.0` 基线 | 当前状态 | 说明与边界 |
| :--- | :--- | :--- | :--- |
| 便携 ZIP 解压运行、版本元数据与 `GracefulQuit` | 必验 | **已通过**（2026-11-28 隔离自查，2026-12-01 用户确认） | 实机验收通过 |
| 默认安装 `%LOCALAPPDATA%\Programs\XinGameMate`（免 UAC、简体中文向导、SmartScreen 边界） | 必验 | **已通过**（2026-12-01 用户确认） | 已连续发布 `v1.0.0`、`v1.1.0`、`v1.2.0` 安装包 |
| 运行中原地覆盖升级 & 游戏占锁 `Overlay.dll` 提示 | 必验 | **已通过**（2026-12-01 用户确认） | 实机覆盖升级与占锁保护验收无问题 |
| 卸载保留资料（默认否）与清空资料（二次确认）及 Vulkan 注册表清理 | 必验 | **已通过**（2026-12-01 用户确认） | 实机卸载与资料保留／清空及注册表清理无问题 |

## 首发与后续范围边界

以上清单覆盖已完成的基础与业务模块（01–12，其中 10 / 11 仅 GLM / Qwen / Doubao 缺真实 Key 保留条件复测）、`v1.0` 收口四步、`v1.1.0` 权限诊断与按需管理员模式／TSF 与第三方中文输入法兼容／游戏内快捷键协同触发、`v1.2.0` 竖屏比例化伴侣与移动端网页视图，以及 `v1.3.0` / `v1.4.0` 兼容与多平台扩展专项。中短期继续聚焦中文 Windows 11 玩家核心体验（`README_EN.md` 作开源仓库门面，暂不纳入全量多语言 UI；自定义 OpenAI 兼容协议模型接入留待后续独立评估）。综合搜索、AI 防剧透提示程度控制、攻略片段／图片固定显示、备忘录富文本与图片附件、网页文件下载、账号与云同步、本地备份导出导入、手柄直接操作伴侣、MOD、模拟器专项适配和游戏存档功能继续冻结，不因本清单自动纳入开发。

当前进度：当前版本 **`v1.3.0`**（详见 [v1.3.0 发布说明](RELEASE-V1.3.0.md)、[v1.2.0 发布说明](RELEASE-V1.2.0.md)、[v1.1.0 发布说明](RELEASE-V1.1.0.md) 与 [v1.0.0 正式版发布说明](RELEASE-V1.0.0.md)）。`v1.3.0` 全部开发、跨架构自动化测试与安装包验证已完成，待用户使用真实 32 位／OpenGL／D3D9 游戏体验验收；下一规划版本为 **`v1.4.0`**（兼容阶段 3：Epic / Ubisoft Connect / EA App）。
