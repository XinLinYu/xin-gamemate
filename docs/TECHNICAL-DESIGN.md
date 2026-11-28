# Xin GameMate 技术设计

状态：已推进至 `v1.1.0`（详见 [v1.1.0 发布说明](RELEASE-V1.1.0.md)，首个正式版见 [v1.0.0 发布说明](RELEASE-V1.0.md)）；工程版本与宿主边界见[工程基础说明](ENGINEERING-FOUNDATION.md)，存储实现见[本机数据说明](LOCAL-DATA.md)，运行识别见[游戏识别与游玩会话](GAME-SESSIONS.md)，记录业务见[游戏记录](GAME-RECORDS.md)，大模型配置与统一 AI 问答见[大模型 API 管理](AI-MODELS.md)与[统一 AI 问答](AI-CHAT.md)。

开发顺序、里程碑切分与用户人工验收矩阵统一记录在[开发待办清单](DEVELOPMENT-PLAN.md)。DXGI 队列、窗口线程与跨进程边界见 [ADR 0005](adr/0005-native-overlay-frame-channel.md)，按已确认程序启用的 Vulkan Layer 见 [ADR 0008](adr/0008-scoped-vulkan-loader-layer.md)，统一 AI 联网门控与上下文直答见 [ADR 0010](adr/0010-provider-builtin-web-search-and-citation-gating.md) 与 [ADR 0011](adr/0011-allow-uninvoked-context-answers-and-realtime-streaming.md)，截图提问与安装交付架构分别见 [ADR 0012](adr/0012-screenshot-question-capture-storage-and-window.md) 与 [ADR 0013](adr/0013-inno-setup-user-scope-installer.md)，启动自动检查升级、SHA-256 后台下载校验及智能覆盖／必要卸载安装策略见 [ADR 0014](adr/0014-auto-update-and-smart-installer-upgrade.md)，权限不匹配显式诊断与按需会话级提权重启见 [ADR 0015](adr/0015-privilege-mismatch-and-opt-in-elevation.md)。

## 1. 已确认技术组合

| 部分 | 已选技术 | 选择理由 |
| --- | --- | --- |
| 应用宿主 | C++ / Win32 | 管理 Windows 窗口、托盘、快捷键、游戏启动与系统交互，并与原生覆盖组件协作 |
| 游戏覆盖 | 职责独立的 C++ 原生图形覆盖与输入组件 | 将游戏内呈现和输入控制从网页、存储与 AI 请求中分离，按实际图形接口适配，具体进程布局随覆盖后端验证 |
| 浏览器 | CEF，主界面承载与覆盖内容分别使用适合的呈现方式 | [官方渲染接口](https://github.com/chromiumembedded/cef/blob/master/include/cef_render_handler.h)提供离屏像素与 Windows 加速纹理回调，可作为覆盖内容的输出基础 |
| 应用界面 | React / TypeScript / Vite 本地静态资源 | 主界面与伴侣共用组件，由桌面宿主承载；采用[官方说明的客户端构建方式](https://react.dev/learn/build-a-react-app-from-scratch)，运行时不需要网站服务器 |
| 数据 | SQLite | 适合[本机应用数据保存](https://www.sqlite.org/whentouse.html)，用于按条目保存记录、对话和窗口设置 |
| API 凭据 | Windows 用户范围 DPAPI | 依据[Windows 数据保护接口](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata)在本机保护凭据，宿主负责保存和使用，外部网页不取得密钥 |

用户已确认采用此组合，决定与取舍见[采用 C++ 原生宿主、CEF 与 React](adr/0004-native-host-cef-react.md)。原生语言与 CEF 本身不提供已经完成的游戏兼容能力，覆盖、输入和真实视频体验仍需在后续实现中验证；本轮依据新的开工指令实施模块 01。

## 2. 职责与进程边界

```mermaid
flowchart LR
    UI["本地 React 界面"] <--> Host["C++ / Win32 应用宿主"]
    Host <--> Data["SQLite 与本机凭据保护"]
    Host <--> AI["模型与联网工具适配"]
    Host <--> Browser["CEF 浏览器进程与页面"]
    Browser --> Frame["像素或纹理输出"]
    Frame -.-> Overlay["原生覆盖与输入组件"]
    Overlay -.-> Game["游戏呈现路径"]
```

虚线路径是尚需重点验证的游戏覆盖部分。

- **应用宿主**负责窗口生命周期、游戏条目绑定、任务调度、凭据使用及本机保存。
- **可信本地界面**通过受控的宿主接口读写应用记录。前端按 React 的组件和状态生命周期工作，不另建一套绕过框架的界面更新路径。
- **外部网页**使用浏览器的正常页面能力，不获得管理本机游戏记录或模型密钥的接口。外网页面与可信应用界面的权限分别处理。
- 浏览器导航、新窗口及外部协议处理均遵循同一规则：网页请求唤起外部软件时拦截并保留页面，不把被拦截请求交由系统自动打开。主界面的 Steam 启动由可信应用操作单独调用，外部网页不能复用该启动权限。
- 浏览器的文件下载与另存为统一由宿主阻止，不提供保存对话框或外部下载器转交，向界面返回首发暂不提供下载的状态。在线页面加载、视频播放与浏览器缓存继续正常工作，不能仅凭 URL 后缀将在线内容误判为下载。
- **覆盖组件**承担必要的画面合成与输入协调。网页加载、AI 网络请求和数据库操作在应用侧处理，不放入游戏绘制热路径。
- **AI 请求**始终绑定发起时的条目、对话组和模型；页面切换不改变归属，确认删除条目后拒绝迟到写入。

保持 CEF 的正常进程、回调与资源生命周期；共享纹理按其官方要求复制到宿主自有资源，再由覆盖路径消费。

## 3. 游戏发现与运行

- Steam 发现只面向本机安装库，先列出候选供玩家勾选或全选；本地发现格式和重复安装识别需要独立适配。
- Steam 条目保存平台身份，启动交由 Steam 入口处理；系统接受启动请求后，仍须识别实际运行的游戏。
- 其他来源保存玩家选定的程序或快捷方式。启动目标和最终游戏进程可能不同，使用识别与手动纠正流程关联到条目。
- 玩家确认纠正时持久保存该安装与条目的匹配，后续启动使用更新后的关系；修改关联不迁移旧条目资料，也不改变已发出 AI 请求的归属。显示名称不作为不同安装之间的唯一识别依据。
- 多游戏运行时，在伴侣取得前台前记录本次唤出的前台游戏，关联到对应条目；不要在本软件窗口已成为前台后再将它误作目标游戏。首次唤出状态按条目管理，游戏新一次运行或软件彻底重开后重置，隐藏、收起和跨游戏切换不单独重置。
- 主界面先导入、游戏中再使用伴侣。唤出目标未对应任何已导入安装时拒绝接入，不为显示确认页先注入未导入程序，也不回退到会激活的桌面伴侣；已导入但匹配不明确时使用覆盖内的纠正流程。
- 条目的内部身份保持稳定，游戏名作为显示信息；运行进程、安装路径与来源是识别依据，不直接充当全部业务记录的身份。
- 图形接口适配按实际游戏调查推进。DX11、DX12、Vulkan 等属于分别验证的路径，游戏标注的“全屏”也需核实实际呈现方式。
- 首发游戏集成范围是发现、添加、启动、运行识别和伴侣适配，不包含 MOD 安装管理或游戏存档读写、导入导出、备份恢复。

模块 05 的识别、原生令牌、保留资料键、首次页面、删除和停止规则已落地，详细限制与检查入口见[游戏识别与游玩会话](GAME-SESSIONS.md)。已通过真实自建进程和 CEF 检查；因 Windows 限制跳过的实际前台检查与指定窗口路由分别记录，不能用后者替代前者或真实游戏覆盖结果。

## 4. 本机数据

| 归属 | 保存内容 |
| --- | --- |
| 游戏条目 | 显示名称、来源、启动关联、运行匹配信息与兼容状态 |
| 游戏条目记录 | 待办、备忘录、攻略标签页、窗口位置、大小和透明度 |
| 对话组 | 标题、历史问题、回答、模型归属、来源、摘要与中断状态 |
| 软件共享 | 模型配置、全局快捷键、主界面关闭偏好、软件设置及内置浏览器的网站数据与登录状态 |

持久化由应用侧统一管理，使用事务和明确的关联约束处理保存、删除与异步回写；SQLite 的外键约束需按其[官方规则](https://www.sqlite.org/foreignkeys.html)启用和使用。

移除条目时，二次确认后清理其关联数据并停止本地任务；共享模型配置、网页登录状态和其他条目保留。重新导入从空白游戏资料开始。

所有游戏条目复用本软件内的一份浏览器 Profile，网站 Cookie、本地存储与登录会话由浏览器正常管理，各站点仍遵循同源与权限规则。应用共享范围限定在内置浏览器，外部浏览器资料不自动导入。条目删除关闭其标签页并清理应用记录，保留共享 Profile；具体资料目录与内核配置在实现阶段验证。

共享网页登录状态不改变 AI 的输入范围：游戏上下文仍来自当前条目的待办与备忘录，模型 API 凭据仍由应用侧独立管理。

主界面关闭统一经过应用宿主的关闭流程，依据本机保存的三态偏好询问、隐藏或退出。仅在玩家确认并记住动作，或主动修改设置时持久化偏好；取消不改变配置。隐藏前确认托盘可用，真正退出统一保存已收到的 AI 内容并标记中断。

首发不提供账号、云同步或备份导出导入。具体用户数据目录与数据库版本迁移由工程侧给出方案，数据与可替换的应用资源分别保存。

模块 03 实现沿用 `%LOCALAPPDATA%\XinGameMate\` 与 `library.sqlite3`，通过 `LocalData` 统一连接、版本迁移、外键、条目资料和凭据保护。目录、受控宿主接口、事务删除与迟到写入边界见[本机数据说明](LOCAL-DATA.md)。

## 5. 统一 AI 工作流

1. 取得当前条目完整待办（含已完成项）与备忘录、条目显示名及不同的来源原名，以及本组最近原文与较早历史摘要。若本轮包含**截图提问**附件（最多 5 张），按 [ADR 0012](adr/0012-screenshot-question-capture-storage-and-window.md) 合并仍在最近原文窗口内的历史截图，单次请求总图片预算不超过 5 张。
2. 校验所选模型配置、可用容量与能力边界，保留输出所需空间；完整游戏记录本身超限时暂不发送，需要生成历史摘要而生成失败时停止本次提问并保留旧摘要、问题与完整记录。若本轮新附截图但所选模型不支持视觉，直接报错拦截并保留草稿，不静默丢图。
3. 在同一实时流式流程中挂载各家官方对话内联网工具（[ADR 0010](adr/0010-provider-builtin-web-search-and-citation-gating.md)、[ADR 0011](adr/0011-allow-uninvoked-context-answers-and-realtime-streaming.md)）：
   - 联网工具报错，或已触发联网检索（含玩家点击「联网重答」）却返回 0 条真实来源时，丢弃异常正文并停止回答，保留原问题与历史供手动重试，不降级或自动重试；
   - 模型自主判断仅需基于当前**游戏上下文**或前文归纳且未调用联网工具时，放行保存已完成回答，明确标注「未联网」并提供一键「联网重答」补救入口。
4. 真实网络来源关联本次检索结果，正文中仅命中已核验来源的链接可点击并在伴侣「搜索」新开攻略标签；历史回答保留生成时的模型归属，后续切换模型只影响新请求。
5. 收起或隐藏继续生成；真正退出保留已收到内容并标记中断；删除单组对话或移除条目时即时取消在途请求、拒绝迟到写回并同步清理关联截图附件文件。

DeepSeek、GLM、Qwen、Doubao 分别适配请求格式、流式响应、联网工具、来源返回与多模态图片传参（含 Qwen 带图自动切换 `multimodal-generation` 流式端点）。基础文字接口兼容不意味着联网或视觉参数相同；原生联网工具与端点差异属于内部适配方案，不拆出玩家手动切换的问答模式或第二套模型配置。

完整容量核算覆盖系统说明、问题、图片附件、游戏记录、聊天上下文、联网资料、工具内容及输出空间；摘要失败或整理后仍超限时停止提问、保留完整记录供手动重试或更换模型，绝不静默丢弃必需上下文或自动重试。

## 6. 替代方案与取舍

| 路线 | 价值 | 需要接受的代价或未决事项 |
| --- | --- | --- |
| C++ 原生宿主、覆盖组件与 CEF（已选） | 原生宿主、CEF 与覆盖组件直接集成，对应用交付、数据和呈现有较直接的控制 | 自行承担覆盖、输入、浏览器集成和维护；不能据此承诺受保护游戏必然兼容 |
| Electron 宿主与 C++ 覆盖组件 | 应用层与网页界面、AI 功能的开发维护较方便，官方提供[离屏渲染与共享纹理输出](https://www.electronjs.org/docs/latest/tutorial/offscreen-rendering) | 仍需原生覆盖、纹理与输入集成，整套运行成本需要实测；本次未采用 |
| C# 宿主与 C++ 覆盖组件 | 游戏库、记录、AI 与设置可使用 .NET 开发，并通过[原生互操作](https://learn.microsoft.com/en-us/dotnet/standard/native-interop/pinvoke)集成组件 | 使用 CEF 时需核实绑定或原生承载接口，增加托管与原生之间的衔接；本次未采用 |
| Overwolf Electron | 提供可独立分发的覆盖承载路线，减少部分基础设施工作 | 官方要求[生产签名](https://dev.overwolf.com/ow-electron/guides/dev-tools/app-signing/)和[应用审批流程](https://dev.overwolf.com/ow-electron/getting-started/release-your-app/)；许可、平台服务和本项目具体兼容范围仍需核实 |
| WebView2 作为浏览器 | Windows 桌面网页承载候选 | 当前查阅的 Composition 与实验纹理资料不足以证明完整网页能够直接接入所需游戏覆盖路径 |

Overwolf Electron 的开发者平台依赖，与本软件是否有玩家账号是两个问题。它不要求额外安装 Overwolf Client，但也不是一个可忽略其生产发行规则的普通 Electron 组件。

## 7. 后续实现中的验证重点

- 应用启动、托盘和快捷键；真实游戏的呈现与输入归还；中文输入与弹出控件。
- 哔哩哔哩、YouTube 的实际播放、登录、清晰度、音画同步及窗口内全屏；CEF 构建中的媒体能力与分发条件。
- 各状态下的进程组内存、CPU/GPU、游戏帧时间和窗口响应；保存标签页不等于同时运行全部网页，页面资源策略另行设计。
- 本机记录的一致性、重启恢复、确认删除、迟到请求和程序退出期间的保存。

这些属于开发质量与适配工作，不能将文档调查记为已通过测试；最终成品验收仍由用户执行。

## 8. 官方依据

- [CEF 官方渲染接口](https://github.com/chromiumembedded/cef/blob/master/include/cef_render_handler.h)与[项目仓库](https://github.com/chromiumembedded/cef)
- [React 的受约束客户端应用构建方式](https://react.dev/learn/build-a-react-app-from-scratch)
- [SQLite 的本机应用适用范围](https://www.sqlite.org/whentouse.html)与[外键约束](https://www.sqlite.org/foreignkeys.html)
- [Windows DPAPI 数据保护](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata)
- [Overwolf 框架对照](https://dev.overwolf.com/ow-native/getting-started/onboarding-resources/framework-overview/)、[生产签名](https://dev.overwolf.com/ow-electron/guides/dev-tools/app-signing/)和[发布流程](https://dev.overwolf.com/ow-electron/getting-started/release-your-app/)

资料核查日期：2026-10-20。具体依赖版本在进入实现阶段时复核并固定。
