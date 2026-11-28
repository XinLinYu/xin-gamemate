---
status: accepted
---

# 权限不匹配显式诊断与按需会话级提权重启

2026-11-28，实测复现了一类高频隐蔽故障：玩家通过游戏加速器（如雷神加速器）以管理员权限拉起 Steam，或手动以管理员身份运行某款游戏，导致所有子游戏继承 High Integrity 权限，而按 [ADR 0013](0013-inno-setup-user-scope-installer.md) 免提权运行（Medium Integrity）的 Xin GameMate 在调用 `CreateToolhelp32Snapshot` 检视图形模块时遭遇 `ERROR_ACCESS_DENIED (5)`。旧实现静默吞错并返回无图形模块，致使游戏一直显示“未运行”、悬浮入口完全不出现且日志零报错。

我们决定：**继续保持默认免提权运行，不修改程序清单为 `requireAdministrator`；改为精确识别并区分“权限不匹配”与“进程受保护”，提供清晰诊断与单次不抢焦点的托盘通知，并为玩家提供手动触发、仅限本次会话的「以管理员身份重启」逃生阀。**

## 关键边界设计

1. **正交识别与精准区分**：普通权限下可通过 `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)` 与 `OpenProcessToken` + `TokenElevation` 无歧义判断目标进程及运行中的 `steam.exe` 是否处于管理员提权状态。`PlaySession.status` 维持 `unconfirmed / running / exited`，另以正交字段 `accessStatus` 区分 `ok`、`privilege_mismatch`（宿主非管理员而目标提权）与 `protected_process`（非提权但仍拒绝访问，例如反作弊或系统保护），避免将未完成图形校验的进程误记为 `running` 污染 Vulkan 路径学习。
2. **提前预警与低打扰触达**：库中存在 Steam 游戏且检测到运行中的 `steam.exe` 已被提权时，主界面顶部提前展示温和提示条；当实际导入游戏命中 `privilege_mismatch` 或玩家在提权游戏内按 `Ctrl+Alt+Space` 时，不进入识别纠正弹层也不尝试无效注入，直接写入诊断日志并针对每个进程最多发出一次不抢焦点的系统托盘通知。
3. **无锁冲突提权交接（`--gamemate-wait-pid` 与 `--do-not-de-elevate`）**：触发「以管理员身份重启」时，先经 `ShellExecuteExW(runas)` 启动携带 `--do-not-de-elevate --gamemate-wait-pid=<旧PID>` 的新实例；若用户在 UAC 弹窗取消，旧宿主不受影响继续运行；若用户同意，新实例在 `CreateMutexW` 与 `CefInitialize` 之前等待旧宿主完整走完 `RequestQuit()` 与 `CefShutdown()` 退出后再接管，避免 CEF `SingletonLock` 冲突与流式 AI 数据丢失。同时在 `ShellApp::OnBeforeCommandLineProcessing` 中仅当当前浏览器进程已提权时追加 `do-not-de-elevate`，在保留 `settings.command_line_args_disabled = true` 安全基线的前提下，阻止 Chromium 138+ / CEF 152 自动降权重启（`CEF_RESULT_CODE_NORMAL_EXIT_AUTO_DE_ELEVATED = 38`）。
4. **跨完整性兼容与升级不中断**：
   - 宿主以管理员身份运行时，覆盖画面共享内存（`Shared`）与截图通道（`CaptureFrame`）显式设置“当前用户 + 管理员 DACL”与 **Medium Integrity SACL（`S:(ML;;NW;;;ME)`）**，使同一提权会话内切往未提权的普通权限游戏时仍能正常挂载悬浮入口与截图，不放开给其他系统用户或低完整性沙箱。
   - 主窗口为 `XinGameMate.GracefulQuit` 调用 `ChangeWindowMessageFilterEx(..., MSGFLT_ALLOW)`，确保普通权限的用户级安装器升级／卸载仍可向临时提权的宿主发送优雅退出消息。
5. **仅限本次会话与诚实边界**：绝不修改快捷方式或注册表，彻底退出后下次正常启动自动回归普通权限；界面醒目提示管理员模式为临时状态，并诚实注明“优先建议普通权限重启 Steam／游戏；管理员模式支持 DX11／DX12，而提权运行的 Vulkan 游戏受 Khronos Vulkan Loader 忽略 `HKCU` 的安全机制限制仍需普通权限运行”。

## 备选方案

- **始终强制 `requireAdministrator` 清单提权**：每次启动均弹 UAC，违背 ADR 0013 用户级免提权定位，扩大内置 CEF 浏览器权限面，且仍无法解决提权 Vulkan 游戏忽略 `HKCU` 的问题。
- **纯普通权限只报错、不提供软件内提权重启**：对强依赖管理员级加速器拉起 Steam 或本身强制提权运行的老游戏／联机游戏不够友好，玩家需手动退出并右键程序图标寻找管理员启动。

## 影响

- 不再出现提权游戏静默失效、日志空白、详情仍显示“未运行”的排查黑洞；
- 宿主默认权限面与安装器零 UAC 体验维持不变；
- 管理员模式下通过主界面直接启动手动 `.exe` 游戏时子进程会继承当前会话提权，已在管理员模式标识与设置页说明退出重开即恢复普通权限。
