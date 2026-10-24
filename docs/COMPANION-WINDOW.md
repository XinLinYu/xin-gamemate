# 伴侣窗口、操作模式与托盘设置

2026-10-23：模块 06 已完成开发及本机自查。沿用现有 Win32／CEF 宿主、原生覆盖通道、游戏识别服务及 SQLite 条目资料；实际游戏和多屏人工验收保留独立边界。

## 运行本轮实测修复版

先彻底退出旧宿主；如果游戏进程加载过旧版覆盖组件，请同时重启该游戏，再运行：

```text
out/build/companion-fixes/app/Release/XinGameMate.exe
```

游戏先从主界面导入，再回到游戏唤出伴侣。展开时，伴侣内操作只给伴侣，点击窗口外的游戏区域立即归还键鼠；输入文字和跨边界拖动不同时触发游戏动作，鼠标捕获丢失也会释放手势。陪伴模式继续整窗穿透，原生覆盖失败时不激活桌面伴侣作为替代。

顶部“纠正游戏识别”在同一游戏内弹层完成；搜索页不再显示“关联当前游戏”复选框，但仍自动拼接游戏名。后退、前进、刷新位于来源选择左侧，切换到记录或 AI 后再回来保留搜索表单、同一个网页实例、导航历史、阅读位置和媒体进度，返回时视频保持暂停。网页采用独立 90% 缩放，可信界面浮层在网页上方合成，命中检测采用相同层级；外网页面仍没有宿主桥。

收起后的浮标中心与最小化按钮中心对齐，拖动浮标后沿用该锚点，靠边展开时作必要的防越界调整。主界面封面保持约 190–210 DIP，宽屏增加列数，窄屏继续适配。

### 视频仍待更换媒体构建

当前固定 CEF 152 标准包实测不支持 H.264／AAC；公开 B 站样本在播放器初始化时检查 `video/mp4; codecs="avc1.42E01E,mp4a.40.2"` 和 `video/mp4; codecs="avc1.42001E, mp4a.40.2"`，分别返回 `false` 和空字符串，随后显示 HTML5 不支持提示。VP8／VP9／AV1 能力正常，媒体依赖尚未更换，B 站播放不计为通过。

诊断入口为 `tests/probe-media.mjs <debug-port> <output-json>`，只针对隔离测试宿主。结果见 `out/verification/companion-fixes-media-final-02/result.json`。修复需要来源和分发条件可核验的媒体版 CEF；尚未开始大体积源码下载或编译。官方构建选项见 [CEF 专有编解码说明](https://support.google.com/webdesigner/answer/10043691?hl=en)。

下一步优先核验可直接集成的同版本媒体构建。若必须自行构建 Chromium／CEF，需先取得用户对大体积下载、磁盘占用和长时间编译的明确授权；取得媒体构建后，再验证实际 B 站视频播放及现有离屏覆盖链路。其余修复可从上述运行入口先行实测。

## 已确认的行为

- 两组软件级快捷键默认是 `Ctrl+Alt+Space`（唤出／收起）和 `Ctrl+Alt+M`（操作／陪伴）。主界面设置可修改；只有系统注册及保存成功才显示为生效。冲突时拒绝新组合并保留旧组合，两个动作不能使用同一组合。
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
