# 伴侣窗口、操作模式与托盘设置

2026-10-23：模块 06 已完成开发及本机自查。沿用现有 Win32／CEF 宿主、原生覆盖通道、游戏识别服务及 SQLite 条目资料；实际游戏和多屏人工验收保留独立边界。

## 已确认的行为

- 两组软件级快捷键默认是 `Ctrl+Alt+Space`（唤出／收起）和 `Ctrl+Alt+M`（操作／陪伴）。主界面设置可修改；只有系统注册及保存成功才显示为生效。冲突时拒绝新组合并保留旧组合，两个动作不能使用同一组合。
- 每次展开均进入操作模式；首次与后续页面继续由本次游玩管理。收起或隐藏时模式键不展开窗口，唤出键可以恢复隐藏的伴侣。陪伴模式保持内容可见并将输入交还游戏，透明度与点击穿透分别管理。
- 伴侣窗口移除 Windows 标题栏，顶部空白可拖动，边缘可缩放；右上角继续只有模式和最小化。底部左侧常驻透明度滑块和百分比，调整即保存；快捷键提示位于右侧并靠右对齐，不再增加设置按钮或弹窗。默认完全不透明，最低保留 30% 可见度。浮标约 44 DIP，可点击展开、拖动及隐藏。
- 同一条目分别保存桌面和游戏内的位置、大小，透明度共用。窗口与浮标在显示器、工作区、DPI 或游戏画面尺寸变化后保持在可操作区域；不同条目的设置互不混用。
- 托盘提供打开主界面、恢复伴侣、恢复悬浮入口、隐藏伴侣及彻底退出。没有当前条目时，悬浮入口和唤出操作引导回主界面选择游戏。托盘不可用时保留主界面作为恢复入口。
- 主界面关闭三态偏好沿用既有实现：默认询问、可记住隐藏或退出、取消不改变偏好、设置可恢复询问。托盘退出始终彻底退出。
- “记录／搜索／AI”导航在本模块接通；记录编辑与 AI 问答分别由 07／11 接入，当前页面不伪造记录或回答。

## 验收

1. 两组快捷键可修改、重启恢复，冲突或保存失败不使原组合失效。
2. 桌面和自建原生目标中验证操作、陪伴、收起、隐藏与恢复，分别检查输入归属、浮标点击和拖动。
3. 两个游戏条目的桌面／游戏内窗口设置与透明度独立保存，软件重开、条目切换和工作区变化后恢复正确；删除后不接受迟到写入。
4. 首次记录、同次后续页面恢复、软件重开重新首次、游戏退出收起以及完整关闭生命周期通过现有宿主入口验证。

构建、策略、真实 CEF 宿主、自建图形目标和人工验收分别记录。自建目标不能证明实际游戏、真正独占全屏、正常保护环境或实际视频网站通过。

## 实现边界与依据

窗口设置保存在统一条目资料的原生保留键 `window.settings`；通用界面资料接口不能覆盖该键。透明度保存请求携带原条目 ID，切换游戏后拒绝旧请求。桌面位置使用工作区坐标，游戏内位置使用目标客户区坐标，分别记录尺寸及 DPI，收起不会把 44 DIP 写成内容窗口尺寸。DXGI 缓冲区与客户区尺寸不同时，内容、裁切和光标采用同一比例映射，输入仍使用客户区坐标。数据库保存失败时保留当前调整并提示重试；透明度及快捷键在保存失败后恢复原值或原注册。

桌面陪伴模式沿用 Win32 分层窗口，透明度由 `SetLayeredWindowAttributes` 应用，点击穿透使用分层窗口的 `WS_EX_TRANSPARENT` 规则；焦点交接失败时保留操作模式并报错。游戏覆盖沿用原有 DX11／DX12 通道，透明度在像素着色器混合时应用，原有图形状态保存与恢复继续生效。位置、缩放及浮标手势沿用有界输入通道，游戏环境验证范围不因此扩大。

2026-10-23 实施前复核的官方资料：[全局快捷键注册与冲突](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerhotkey)、[分层窗口和输入穿透](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features)、[窗口透明度](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setlayeredwindowattributes)、[显示器定位](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-monitorfromrect)、[DPI 变化建议矩形](https://learn.microsoft.com/en-us/windows/win32/hidpi/wm-dpichanged)、[Direct3D 常量缓冲区](https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-resources-buffers-constant-how-to)。CEF 拖动区域继续复用固定版本头文件 `include/cef_drag_handler.h` 的 `OnDraggableRegionsChanged` 扩展点。

## 复现入口

```powershell
ctest --test-dir out/build/windows-x64 -C Release --output-on-failure
./scripts/verify-module06.ps1
./scripts/verify-module02.ps1 -Suite all
./scripts/verify-module05.ps1
```

三个宿主脚本均使用独立 Profile，检查正常退出、CEF 关闭完成及无残留子进程。可用 `-BuildDirectory` 指向已构建目录，使用 `-OutputDirectory` 指定新的证据目录。

## 本机验证结果

完整构建、TypeScript／Vite 构建和 CTest 的 6 个套件全部通过。45 项真实 CEF／Win32 窗口检查验证了无标题栏、顶部拖动与四角命中、左右底栏及窄窗口无重叠、透明度调整后自动保存、保存失败回退、两组快捷键的实际系统注册与冲突拒绝、隐藏／收起／托盘恢复、条目隔离及软件重启恢复。主界面 111 项及游玩会话 56 项回归通过，会话检查有 1 项实际前台焦点因 Windows 限制明确跳过。

网页／原生链路 42 项通过、跳过 0 项，包含中文输入、视频状态、拖动缩放、浮标手势取消及旧位置像素恢复。CEF 在快速缩放时可能先回调中间尺寸，因此在 `OnPaint` 检查尺寸并通过其正常生命周期补发有限次数的最终尺寸通知，失败保留诊断和重新展开的恢复提示。

证据位于 `out/verification/module06-20261023/`：完整构建见 `build-inline-opacity.log`，原生套件见 `ctest-inline-opacity.log`，最终窗口检查见 `windows-inline-final/`，网页／图形链路见 `browser-inline-opacity/browser/results/`，会话回归见 `sessions-inline-final/`，主界面回归见 `regression-02/host/results/`。所有最终宿主实例退出码为 0，记录 `app.shutdown_complete`，子进程无残留；测试没有修改正式用户资料。

## 验证窗口的残影

2026-10-23 用户指出自建 `graphics verification` 窗口拖动后的残留。原因已定位到测试程序的 `--serve` 循环：此前只调用 `Present`，没有逐帧重绘背景，因此保留了以前绘入的伴侣像素。已改为每帧先绘制背景，再提交覆盖画面，并加入移动后旧位置的真实缓冲区像素回读检查。

该修复针对验证程序，不能据此宣称所有实际游戏均无残影。当前覆盖在游戏缓冲区上合成画面；实际游戏如果采用保留旧缓冲或局部重绘，需要在模块 02／12 的具体呈现路径中验证，不能用测试程序清屏替代兼容性证明。
