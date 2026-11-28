---
status: accepted
---

# Windows 11 正式安装交付采用用户级 Inno Setup 而非 MSIX

2026-11，确定模块 12 的 Windows 11 独立安装交付采用 **Inno Setup 用户级安装程序**，正式产品显示名称定为 **`Xin GameMate`**、发布者为 **`Xinlindeyu`**，系统最低要求定为 **Windows 11 21H2（Build 22000）x64**（静态 MSVC CRT `/MT`，无需额外安装 VC++ 运行库）。安装向导采用简体中文、跳过独立的 EULA 协议页（第三方开源许可集中存放于 `licenses/` 并在主界面 `设置 → 关于` 提供直达入口），默认安装至 `%LOCALAPPDATA%\Programs\XinGameMate`，无需 UAC 管理员提权，支持原地覆盖升级，提供开始菜单与默认勾选的桌面快捷方式及完成页默认勾选的「立即启动 Xin GameMate」，`v1.0` 不注册开机自动启动。同步产出一份免安装便携分发包 `XinGameMate-<version>-portable-x64.zip` 与 `SHA256SUMS.txt`；暂未持有商业代码签名证书前按未签名包交付并在发布说明中如实注明 SmartScreen 提示边界。

## 关键边界决策（2026-11-28 收敛）

- **便携包数据目录**：免安装便携 ZIP 与安装版**共用 `%LOCALAPPDATA%\XinGameMate\`**，不在程序同级目录混写数据库、DPAPI 凭据或数百 MB 浏览器缓存，避免便携试用到正式安装的数据割裂及解压目录只读／同步盘冲突（自动化测试隔离继续使用 `--gamemate-test --gamemate-data-dir`）。
- **升级与卸载时的进程及文件锁**：安装／卸载前先通过受控优雅退出信号触发正在运行的宿主走完整 `RequestQuit()`（保存中断 AI 与 `CefShutdown`，不强杀）；若检测到 `XinGameMate.Overlay.dll` 仍被运行中的游戏进程占用，明确提示玩家先关闭游戏并点击重试，绝不强杀游戏，也不采用静默延迟重启替换以免重启前新旧宿主与覆盖 DLL 协议版本错配。
- **卸载与 Vulkan `LoaderSettings` 清理**：交互式卸载在确认移除软件后弹出独立二次询问框且**默认焦点为「否（保留资料）」**，明确列出清空范围并注明绝不影响任何游戏安装或存档；静默卸载（`/VERYSILENT`）默认严格保留资料，仅在显式传入 `/PURGEDATA` 时清空；原地覆盖升级始终静默保留资料，绝不触发清空询问。**无论是否清空资料**，卸载前必须先撤销失效的 `HKCU\SOFTWARE\Khronos\Vulkan\LoaderSettings` 自有注册项，或从第三方合并配置中精准剥离 `xin_gamemate_owned: true` 段落（绝不破坏其他软件配置）；保留资料时留存 `programs.json` 供重装后自动重建，清空资料时连同用户目录一并删除。

## 备选方案

- **MSIX 打包**：虽然是微软推荐的现代打包格式，但 MSIX 强制要求受信证书签名，且其文件系统与注册表虚拟化容器会与按程序启用的 Vulkan Layer（`HKCU` `LoaderSettings` JSON 指向程序目录内 `XinGameMate.Vulkan.json` 与覆盖 DLL）及跨进程加载路径产生兼容冲突，维护与排障成本过高。
- **仅提供免安装压缩包（Portable ZIP）**：缺少标准安装向导、开始菜单／桌面快捷方式、覆盖升级与卸载清理流程，不符合独立安装交付预期。
- **严格绿色便携（数据写程序同级 `data/`）**：会造成便携版与安装版资料分裂，且 Windows 用户范围 DPAPI 凭据跨机本身不可解密，反而容易误导用户并带来权限／缓存膨胀问题。

## 影响

- 安装目录与用户数据目录严格分离（程序在 `%LOCALAPPDATA%\Programs\XinGameMate`，用户资料在 `%LOCALAPPDATA%\XinGameMate`），覆盖升级与便携试用均不破坏已有数据库、DPAPI 凭据、截图附件与浏览器会话。
- Vulkan Layer 配置可稳定引用真实磁盘路径，且卸载后不留悬空配置，重装后自动恢复。
- 模块 12 在本机使用隔离 `/DIR` 与隔离数据目录自查安装、升级与双路径卸载以保护开发者既有正式资料，并在独立 Windows 11 环境中留作人工验收矩阵实测。
