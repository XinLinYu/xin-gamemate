# 本机数据与凭据基础

模块 03 沿用现有 C++ 宿主、Windows SQLite 与用户范围 DPAPI。条目资料、共享设置和凭据由同一存储入口管理；记录编辑已由模块 07 接入，大模型配置由模块 10 接入，AI 多组对话与摘要由模块 11 接入。

## 数据位置与升级

正式数据位于 `%LOCALAPPDATA%\XinGameMate\`，与可替换的程序及 `ui/` 资源分开：

| 位置 | 归属 |
| --- | --- |
| `library.sqlite3` | 游戏条目、条目资料、共享软件设置及 DPAPI 凭据密文 |
| `covers/` | 以条目 ID 命名的游戏封面 |
| `ai-attachments/<game_id>/` | 已发送截图提问的独立 JPEG 附件（未发送草稿仅存运行期内存），随对话删除或条目移除连带清理 |
| `cef/ui/` | 可信应用界面的浏览器资料 |
| `cef/web/` | 所有游戏共用的内置网页 Profile，由 CEF 管理 |
| `vulkan/` | 按已确认程序生成的 Vulkan LoaderSettings（`vk_loader_settings.json`、`programs.json` 与集成前备份）；卸载时自动清理悬空注册项与自有段落 |
| `updates/` | 自动更新后台下载并经 Windows CNG SHA-256 校验通过的正式安装包缓存（`XinGameMate-Setup-<ver>-x64.exe`）；每次启动检查自动清理旧版本及未完成的 `.part` 文件 |
| `logs/` | 仅记录事件与错误码的运行诊断（主界面「设置 → 关于」提供只读打开目录入口） |

`LocalData` 负责唯一连接的创建、外键启用、锁和数据库版本；游戏库继续通过这个连接操作，不另建数据库。当前数据库为版本 6：旧库 `user_version=0` 至版本 5 在同一事务中补齐所需结构并升级，保留游戏 ID、来源、启动入口、封面、设置、通用条目资料、记录、模型配置、凭据与历史对话。版本 2 新增的 `game_records` 保留；版本 3 新增来源名称、自定义名称标记、置顶顺序和元数据缓存时间；版本 4 新增软件共享表 `model_configs` 存储扁平单层大模型配置元数据（服务商、名称、模型／接入点 ID、服务地址、上下文上限与输出预留、验证状态与说明），对应密钥继续加密存放在 `credentials` 表（键格式 `model.<config_id>`），全局默认配置 ID 保存在 `preferences` 的 `defaultModelConfigId`；版本 5 新增按条目归属的 `ai_conversations` 与 `ai_turns`（外键均带 `ON DELETE CASCADE`），并在启动打开数据库时自动将遗留的 `status='streaming'` 轮次恢复为 `interrupted`；版本 6 在 `ai_turns` 新增 `attachments_json` 与 `skipped_history_images` 支持截图提问（见 [ADR 0012](adr/0012-screenshot-question-capture-storage-and-window.md)）。安装版与免安装便携 ZIP 共用 `%LOCALAPPDATA%\XinGameMate\`；卸载默认保留本目录，仅在玩家二次确认或静默显式传 `/PURGEDATA` 时彻底清空（见 [ADR 0013](adr/0013-inno-setup-user-scope-installer.md)）。旧名称无法确认来源时保留为玩家名称，不被自动更新覆盖。升级失败回滚；较新版本或损坏的数据库报错并保留原文件，不清空后重建。未增加云同步或备份导出导入。

## 归属、保存与删除

- `games.id` 是稳定条目身份，名称仅用于显示。重复导入现有安装保留 ID 和资料；同名不同安装互相独立。
- `entry_data` 以条目 ID 与资料键关联内容，外键使用 `ON DELETE CASCADE`。资料键只是数据库中的名称，不能指定文件路径。后续模块按实际需求接入业务结构，不在本步预建待办、标签页或对话编辑功能。
- 可信主界面和伴侣共用 `data.read`／`data.write`。不存在的资料返回 `value: null`，保存的空文本返回空字符串；写入成功在提交后返回，失败返回错误且保留上次保存值。单次资料值上限为 48 KiB，完整桥消息仍受现有 64 KiB 限制，超限明确拒绝，不截断内容。
- 模块 05 的实际程序匹配复用 `entry_data` 的 `recognition.*` 保留键，由原生识别纠正流程管理，通用界面资料接口不能读写。条目只由主界面导入，游戏内纠正只更新已有条目的匹配；删除按现有外键清理，进程与确认令牌只保留在内存。详见[游戏识别与游玩会话](GAME-SESSIONS.md)。
- 模块 06 使用 `window.settings` 保留键保存当前条目的桌面／游戏内位置与大小、DPI 及共用透明度，由原生窗口流程管理。通用资料接口不能读写该键；透明度保存携带并核对原条目 ID，切换或删除后的旧请求不写入其他条目。全局快捷键复用软件共享 `preferences`，注册及保存均成功后才切换生效组合。详见[伴侣窗口说明](COMPANION-WINDOW.md)。
- 模块 07 的待办与备忘录使用同一连接中的 `game_records`，逐条保存并核对修订版本，避免双窗口旧快照覆盖。`ReadRecords`／`records.list` 返回完整记录，包含已完成项；条目删除级联清理，并通知可信界面清除缓存及草稿。单条容量与完整读取约定见[游戏记录](GAME-RECORDS.md)，已有通用资料接口不变。
- 移除沿用现有二次确认。取消不调用删除；确认后，游戏条目与关联资料在同一事务删除，失败全部回滚。成功后使旧导入候选失效、关闭该条目的网页与覆盖、隐藏伴侣，并清理封面。封面文件清理失败只记录错误码，不将已经提交的数据删除显示为失败。
- 所有资料写入都校验原条目存在，外键再次约束实际写入；不通过写入接口重建父条目。删除后重新选择安装得到新 ID，原 ID 的迟到结果始终拒绝。后续异步任务必须保留发起时的 ID，不改绑到当前条目。
- 删除游戏保留其他条目、软件设置、模型配置与凭据、共享网页 Profile、游戏安装与存档。模块 11 的在途 AI 任务取消与 `ai_conversations` / `ai_turns` 级联清理已接入同一删除边界，详见[统一 AI 问答说明](AI-CHAT.md)。

## 凭据

`credentials.save` 接收可信界面填写的密钥，用 `CryptProtectData` 加密后只保存 BLOB；不使用机器范围标志，禁止系统交互提示，并将凭据 ID 作为附加熵，避免不同配置的密文互换。`credentials.status` 只返回是否保存，`credentials.remove` 删除该凭据；没有返回明文或从 JavaScript 调用解密的接口。已保存不代表模型鉴权通过。

原生功能通过 `UseCredential` 在操作期间读取明文，操作结束或异常时擦除 DPAPI 返回的明文内存并释放。解密失败提示使用原 Windows 用户或重新保存，诊断只记录事件与系统错误码。外部网页继续使用独立的无宿主桥客户端，可信页面的子框架也不注入宿主接口。

官方依据：[DPAPI 加密](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata)、[解密与完整性校验](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptunprotectdata)、[SQLite 外键](https://www.sqlite.org/foreignkeys.html)、[数据库版本字段](https://www.sqlite.org/pragma.html#pragma_user_version)。实现前已于 2026-10-22 复核。

## 验证入口

构建后运行 CTest 的 `host_policy`、`game_library`、`local_data`，验证迁移、恢复、归属、DPAPI、失败回滚和删除并发边界。

```powershell
./scripts/verify-module03.ps1
```

该脚本只创建独立测试 Profile，经真实 CEF 宿主桥保存资料与凭据，连续启动四次，验证保存后恢复、取消／确认删除、迟到写入拒绝、其他条目与共享资料保留，以及删除凭据后重开。每次正常退出，并检查进程退出码、CEF 关闭记录与子进程释放。可用 `-BuildDirectory` 指向独立构建，`-OutputDirectory` 指定新的证据目录；不会覆盖已有测试数据库。

测试使用虚构密钥和隔离数据。真实服务商鉴权、实际网站登录与真实游戏覆盖不属于这些检查的证明范围。
