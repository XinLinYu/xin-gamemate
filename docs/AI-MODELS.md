# 大模型 API 管理（模块 10）

模块 10 在主界面底部 Dock 的「模型配置」页及 `Ctrl+K` 快捷命令面板中提供 DeepSeek、GLM（智谱 BigModel）、Qwen（阿里云百炼）与 Doubao（火山方舟）四家服务商的配置管理与真实联网探测能力，为模块 11（统一 AI 问答与对话记录）提供受控的模型与凭据基础。架构取舍见 [ADR 0010](adr/0010-provider-builtin-web-search-and-citation-gating.md)。

## 领域模型与存储边界

- 采用扁平单层**模型配置（Model Configuration）**，保存在共享 SQLite 数据库（`user_version = 4`）的 `model_configs` 表中，归属于软件共享资料；删除游戏条目不影响任何模型配置。
- 每条模型配置独立拥有一份通过 Windows 用户范围 DPAPI 加密的**模型凭据（Model Credential）**，存放于 `credentials` 表的保留键 `model.<config_id>`。通用 `credentials.*` 桥接接口拒绝操作 `model.*` 前缀，密钥只能经主界面 `models.save` / `models.remove` 原子维护，永不回显明文给前端，也不写入日志或外部网页。
- 全局默认配置 ID 存于 `preferences` 的 `defaultModelConfigId`。删除默认配置时同步清空该键，不擅自顺延到其他付费模型配置。
- 伴侣窗口仅允许读取 `models.providers` 与 `models.list`，不允许修改、删除或测试模型配置。

## 四家服务商协议与预设

| 服务商 | 官方默认地址 | 推荐支持联网模型（默认上下文 / 输出预留） | 协议与联网方式 |
| --- | --- | --- | --- |
| DeepSeek | `https://api.deepseek.com` | `deepseek-flash`（128K / 8K）<br>`deepseek-v4-pro`（128K / 8K） | Responses API（`/v1/responses`）内置 `deepseek_web_search`；不支持服务端内置联网的模型标为「不支持联网」，不隐式转走按次计费的独立搜索接口 |
| GLM（智谱 BigModel） | `https://open.bigmodel.cn/api/paas/v4` | `glm-4-plus`（128K / 4K）<br>`glm-4.5`（128K / 8K）<br>`glm-4-air`（128K / 4K） | 通用 PaaS `/chat/completions` 内置 `web_search` 工具并开启 `search_result: true` |
| Qwen（阿里云百炼） | 北京：`https://dashscope.aliyuncs.com`<br>国际：`https://dashscope-intl.aliyuncs.com` | `qwen-plus`（131K / 8K）<br>`qwen-max`（32K / 8K）<br>`qwen-turbo`（131K / 8K） | 百炼原生协议开启 `enable_search`、`forced_search` 与 `enable_source`，解析 `output.search_info.search_results` |
| Doubao（火山方舟） | `https://ark.cn-beijing.volces.com/api/v3` | `doubao-seed-1-6-250615`（128K / 8K）<br>支持手填接入点 ID（`ep-...`） | 方舟 Responses API（`/responses`）内置 `web_search` 与 `url_citation`（需在控制台开通联网内容插件） |

允许玩家手动填写任意模型／接入点 ID 及覆盖合法的 `https://` 服务地址（请求协议仍按所选服务商适配器执行，非官方默认地址在界面给出兼容提示）；生产环境严格禁止非 `https://` 地址，且 WinHTTP 禁用重定向与 Cookie，防止凭据越界泄露。

## 保存、测试与状态机

- **保存与测试解耦**：离线即可保存；编辑已有配置时，仅改配置名称、上下文上限或输出预留保留原验证状态，改动服务商、模型 ID、服务地址或 API 密钥任一项自动重置为 `unverified` 并递增 `config_revision`。
- **测试连接与联网能力**：发送一次极简真实联网探测请求（界面旁注明示产生微量 API 费用），在原生后台线程通过 `UseCredential` 解密密钥并经 WinHTTP 系统自动代理发出请求，响应经敏感词脱敏后分流为 `verified`（收到至少 1 条真实 `http(s)://` 来源引用）、`no_web_search`（基础连通但无来源或服务商明确拒绝联网工具）或 `failed`（鉴权、余额、限流、网络、地址或协议错误）。若测试期间配置已被修改或删除，`config_revision` 校验会阻止陈旧测试结果覆盖新状态。

## 验证入口与边界

```powershell
ctest --preset windows-x64
./scripts/verify-module10.ps1
```

- CTest 的 `host_policy`、`local_data` 与 `ai_models` 覆盖 URL/方法策略、SQLite v0–v3 → v4 升级、DPAPI 凭据原子清理、四家请求拼装、来源解析、错误分流、密钥脱敏与并发修订保护。
- `scripts/verify-module10.ps1` 在隔离 Profile 下经真实 CEF 宿主与本机回环 HTTP 测试服务连续启动两次，验证 UI 交互、真实 WinHTTP 联网探测、四态展示、改名保态、换密重置、删除默认置空、重启恢复与零明文泄露。
- 上述自动检查均使用隔离夹具与回环桩响应，**不替代四家真实账号 API Key 的实网验证**；四家实网验收记录留待具备真实有效凭据后分别补齐。
