---
status: accepted
---

# 32 位游戏内置短生命周期辅助接入、D3D9 / OpenGL 后端与跨架构共享通道边界

2026-12-01，`v1.2.0` 覆盖组件仍限定为 Windows x64 的 DX11 / DX12 / Vulkan（`XinGameMate.Overlay.dll`），导致 32 位（x86）、Direct3D 9 与 OpenGL 游戏直接因架构不匹配（`stage=architecture code=216`）或缺少绘制后端而无法呈现悬浮入口。为补齐老游戏、独立游戏与日厂作品的通用兼容，同时维持单一安装体验与清晰的权限边界，我们决定：

1. **宿主维持纯 x64，随主包同目录内置短生命周期 x86 辅助程序**：
   - 主程序与内置浏览器（`XinGameMate.exe`、`XinGameMate.dll`、CEF、React、SQLite）继续保持纯 x64，不分发双份完整宿主。
   - 在同一安装目录（与便携 ZIP 同目录）随包附带 32 位覆盖组件 `XinGameMate.Overlay.x86.dll` 与轻量 32 位辅助程序 `XinGameMate.OverlayHelper.x86.exe`，无需用户单独安装，无快捷方式，不常驻后台。
   - 宿主检测到目标`实际游戏进程`为 32 位（WOW64）时，以静默子进程拉起 `XinGameMate.OverlayHelper.x86.exe`；辅助程序复核目标 PID、进程创建时间与同目录 DLL 身份，通过标准 32 位 Win32 API 完成 `LoadLibraryW` 与 `StartOverlay` 启动后立即退出。辅助程序不访问网络、不读写用户资料，并自然继承宿主当前权限（含`管理员模式`）。
   - 接入建立后，画面、输入、中文输入法候选、快捷键与纯净抓帧继续由 x64 宿主与 32 位覆盖 DLL 经同一套跨架构共享内存直接交互；`overlay_protocol.h` 对 `Shared`、`CaptureFrame`、`Input`、`Candidates` 保持固定字宽布局并在 x86 / x64 双架构编译期以 `static_assert` 校验结构体大小与关键字段偏移一致。

2. **新增原生 Direct3D 9 与 OpenGL 覆盖后端并保持功能对等**：
   - 在 x64 与 x86 覆盖组件中同步实现 **Direct3D 9**（`d3d9.dll` 的 `Present` / `PresentEx` / `Reset` / `ResetEx` 挂钩、资源重建与设备状态保护）与 **OpenGL**（`opengl32.dll` 的 `wglSwapBuffers` 挂钩、Core / Compatibility Profile 兼容绘制与上下文状态保护）。
   - D3D9 与 OpenGL 保持与 DX11 / DX12 / Vulkan 的完整体验对等，包括透明度、双向缩放与软件光标、原生中文输入法候选框渲染，以及绘制伴侣前的后缓冲区纯净抓帧（用于`截图提问`，失败时回退窗口抓图）；并通过线程局部呈现守卫与 DXGI / Vulkan 路径安全共存，避免经转接层或双 API 封装引发重复绘制。

3. **32 位暂不维护独立 Vulkan Loader 配置链**：
   - Windows 上 32 位 Vulkan 游戏极为罕见，维护另一套 `WOW6432Node` 注册表与 `XinGameMate.Vulkan.x86.json` 清单及卸载清理逻辑收益过低。`v1.3.0` 的 32 位覆盖聚焦 **`D3D9 / D3D11 / OpenGL`**（现有 DX12 代码若可直接编过则顺带保留，不做专项投入），64 位覆盖 **`D3D9 / D3D11 / D3D12 / OpenGL / Vulkan`**；32 位 Vulkan 明确记为当前不支持范围。

## 备选方案

- **由 x64 宿主自行解析 PE32 导出表直接跨架构注入**：可减少一个约 200 KB 的辅助可执行文件，但必须手写 32 位 PE 导出解析并兼容 Windows 11 下 `kernel32.dll` 向 `kernelbase.dll` 的转发导出与 WOW64 远程线程差异，维护脆弱且排障成本高。
- **同步实现 32 位 Vulkan `WOW6432Node` LoaderSettings**：需要额外维护双份注册表合并、备份与卸载剥离逻辑，在真实目标游戏极少的情况下显著增加破坏第三方 Vulkan 层的风险。
- **D3D9 / OpenGL 首期不做绘制前纯净抓帧、仅依赖桌面窗口抓图回退**：在真正独占全屏游戏中容易黑屏，在窗口化游戏中则会把伴侣窗口自身一并截入画面，削弱`截图提问`一致性。

## 影响

- 构建体系新增轻量 x86 CMake 子构建目标（仅依赖 MinHook 与 Windows 系统图形库，不依赖 CEF），纳入统一构建与发布脚本。
- 安装与升级脚本（`installer/XinGameMate.iss`）的占锁检查（`EnsureFilesUnlocked`）需同时覆盖 `XinGameMate.Overlay.dll` 与 `XinGameMate.Overlay.x86.dll`，避免正在运行的 32 位游戏在覆盖升级或卸载时造成组件版本混用。
- `overlay_protocol.h` 后续任何字段增改必须同时通过 x64 与 x86 协议 ABI 静态断言与单测。
