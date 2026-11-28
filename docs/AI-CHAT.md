# 统一 AI 问答与对话记录（模块 11）

模块 11 为游戏内伴侣窗口「AI」页与主界面游戏详情「记录 / AI 历史」视图提供统一的联网攻略问答与按游戏隔离的多组对话管理。所有外部模型网络请求与 DPAPI 凭据解密均在原生 C++ 进程内完成，绝不向可信前端或外部网页暴露明文 API 密钥。

## 架构与数据模型

- **SQLite 版本 6**（复用现有 `LocalData` 单连接，`PRAGMA foreign_keys = ON`）：
  - `ai_conversations`：按 `game_id` 归属（`ON DELETE CASCADE`），记录 `id`、`title`、`model_config_id`、`summary`、`summary_through_turn_id`、`created_at`、`updated_at`。删除某条模型配置时仅清空 `model_config_id`，不删历史对话。
  - `ai_turns`：按 `conversation_id` 与 `game_id` 双外键级联（`ON DELETE CASCADE`），记录每轮 `question`、`answer`、`reasoning`、`sources_json`、`attachments_json`（仅保存独立 JPEG 相对文件名与尺寸元信息，不写 BLOB）、`skipped_history_images`、`status`（`streaming` / `completed` / `failed` / `interrupted`）、`stage`（`preparing` / `summarizing` / `searching` / `answering`）、`error_code`、`error_message`、历史归属快照（`provider`、`model`、`model_name`）及时间戳。
  - 独立截图附件与生命周期（[ADR 0012](adr/0012-screenshot-question-capture-storage-and-window.md)）：未发送草稿仅暂存于内存 `DraftAttachmentStore`（通过受控本地路径 `/assets/ai-drafts/<uuid>.jpg` 预览，退出即释放不落盘）；发送后经 Windows WIC 压缩为长边上限 `1920px` 的 JPEG 存入 `%LOCALAPPDATA%\XinGameMate\ai-attachments\<game_id>\<uuid>.jpg`（通过 `/assets/ai-attachments/<game_id>/<uuid>.jpg` 只读加载，维持严格 `img-src 'self'` CSP）；删除单组对话或移除游戏条目连带彻底删除对应文件与目录。
  - 启动恢复：宿主打开数据库时自动将异常遗留的 `status='streaming'` 轮次转为 `interrupted` 并清空 `stage`，保留中断前已落盘的已核验片段与已持久化附件，重启后绝不自动续发。
- **权限边界**：
  - 伴侣窗口开放完整问答、截图抓帧与分组管理接口（`ai.conversations`、`ai.turns`、`ai.create`、`ai.rename`、`ai.selectModel`、`ai.send`、`ai.retry`、`ai.stop`、`ai.deleteConversation`、`ai.openSource`、`ai.captureScreen`、`ai.stageImage`、`ai.cropDraft`、`ai.discardDraft`、`ai.restoreTurnAttachments`），且校验 `gameId` 必须匹配当前伴侣条目。
  - 主界面仅开放只读查询（含只读回看历史截图缩略图与大图灯箱）与单组删除（`ai.conversations`、`ai.turns`、`ai.deleteConversation`），调用 `ai.send` / `ai.create` / `ai.openSource` / `ai.captureScreen` / `ai.stageImage` 等均返回 `403`；主界面点击来源引用仅复制链接，不唤起系统外部浏览器。
  - `ai.openSource` 在原生侧校验目标 URL 必须精确属于当前游戏已保存的已核验 `sources_json` 列表，且为合法 `http(s)://` 地址，通过 `GuideBrowser::OpenSourceUrl` 在伴侣「搜索」页新开攻略标签并持久化至 `browser.guide-session`。

## 四家服务商流式联网与门控规则（ADR 0010 / ADR 0011）

`AiChatService`（`native/ai_chat.h` / `native/ai_chat.cpp`）基于同步 WinHTTP + `WinHttpQueryDataAvailable` 逐分片实时读取 SSE 流（系统自动代理，禁用重定向与 Cookie）：

| 服务商 | 流式问答接口 | 内置联网参数（日常自动 / 联网重答） | 摘要接口（联网关闭） |
| --- | --- | --- | --- |
| DeepSeek | `POST /v1/responses` (`stream: true`) | `tools: [{ type: "deepseek_web_search" }]`（模型自主决策，联网重答附加明确检索指令） | `POST /v1/responses`（无 `tools`，`stream: false`） |
| 智谱 GLM | `POST /chat/completions` (`stream: true`) | `tools: [{ type: "web_search", web_search: { enable: true, search_result: true } }]` | `POST /chat/completions`（无 `tools`，`stream: false`） |
| 通义千问 Qwen | DashScope 原生 `POST /api/v1/services/aigc/text-generation/generation`（含图片时自动切换至 `multimodal-generation/generation` 并解析数组 `content`，头 `X-DashScope-SSE: enable`，`incremental_output: true`；或兼容模式 `/chat/completions`） | `enable_search: true` + `search_options: { forced_search: false, enable_source: true }`（点击「联网重答」与模型探测时 `forced_search: true`） | 同接口（纯文本，`enable_search: false`，`stream: false`） |
| 豆包 / 火山方舟 | `POST /responses` (`stream: true`) | `tools: [{ type: "web_search", limit: 8, max_keyword: 3 }]` | `POST /responses`（无 `tools`，`stream: false`） |

核心门控与上下文规则：

1. **实时流式呈现与精细来源门控（ADR 0011）**：每轮请求均挂载官方对话内联网工具；首字到达前或服务端执行检索期间展示真实阶段（`searching`），收到正文增量后即实时流式呈现，收到真实 `http(s)://` **来源引用**后动态附挂来源列表。结果分流规则：
   - **联网工具失败**（如 Responses API 中 `web_search_call` 状态为 `failed` 或服务端返回联网错误）：丢弃异常正文并判 `failed`（`search_failed`）。
   - **已触发联网但 0 条来源**（或玩家显式点击「联网重答」后仍 0 条来源）：丢弃未核验正文并判 `failed`（`no_sources`），防止检索失败时硬编。
   - **未触发联网但正常返回正文**（例如仅查询／整理玩家自己的待办与备忘录，或归纳前文）：放行保存为 `completed`（`sources: []`），伴侣窗口与主界面只读 AI 历史均明确标注「未联网」，未核验链接仍退化为纯文本；伴侣窗口提供一键「联网重答」原地补救。
   - **中断恢复**：收到正文增量前中断仅保留原问题并标记 `interrupted`；已开始呈现正文后中断则保存已呈现片段并标记 `interrupted`。
2. **完整游戏记录与双名注入**：每次提问自动注入当前游戏的 `显示名称`、不同的 `来源原始名称` 以及**完整待办（含已完成项）与完整备忘录**；系统提示词明确区分“外部游戏攻略与机制必须联网核对”与“纯本地记录查询或前文归纳可直接作答”。记录为空时允许正常提问并给予温和提示。若系统提示 + 完整记录 + 当前问题已超出模型输入预算，则发送前即中止并提示 `records_too_large`。
3. **按需对话摘要**：仅当完整请求超出当前模型上下文预算时触发，保留最近 2–4 轮 `completed` 对话原文，将更早已完成轮次与旧摘要交由当前所选模型（关闭联网）压缩为摘要并落盘，不删除任何原始轮次。摘要失败保留旧摘要并停止（`summary_failed`）；整理后仍超限停止（`context_overflow`）。`failed` 与 `interrupted` 轮次仅展示于界面，不进入后续对话历史。
4. **截图提问、五图有界滑窗与不支持视觉分流（ADR 0012）**：
   - 游戏中点击「截取游戏画面」优先由 DX11 / DX12 / Vulkan 覆盖层在 `Present` 绘制伴侣 UI 之前抓取纯净游戏后缓冲区（桌面或未接入状态自动回退至 `PrintWindow` / `BitBlt` 目标窗口客户区），同时支持输入框 `Ctrl+V` 粘贴剪贴板图片；单轮最多 5 张，支持预览、一键使用全图或框选局部裁剪与删除。
   - 每次发出请求总图片上限为 **5 张**：优先包含当前轮 1–5 张新图，剩余配额按时间倒序附带仍在最近原文窗口内的历史轮次截图；已压缩进对话摘要的更早轮次不再重复传图（摘要请求始终为纯文本）。
   - 若**本轮新附截图**且模型拒绝视觉输入，严格判 `failed`（`vision_unsupported`）并自动保留文字与截图草稿，绝不静默丢图降级；切换支持视觉的模型后可直接原地「重试」复用已持久化 JPEG。若**本轮纯文字追问**但滑窗附带了历史旧图并被纯文本模型拒绝，则自动跳过历史旧图重试一次并在界面标注「未回看旧截图」轻提示。
5. **并发、快照与安全清理**：同组对话严格串行（支持「停止生成」即时关闭底层 WinHTTP 请求句柄）；不同对话组与不同游戏条目可并行运行。任务启动时捕获模型配置与凭据快照，请求期间删除模型配置不影响已发起请求正常完成。删除对话组、移除游戏条目或软件彻底退出均立即取消对应请求，拒绝迟到回写，并在日志与错误提示中对密钥做脱敏擦除。

## 界面与安全渲染

- **安全 Markdown（`ui/src/SafeMarkdown.tsx`）**：零 `dangerouslySetInnerHTML`，不解析原始 HTML；行内 `[标题](URL)` 仅在 URL 精确命中本轮已核验来源集合时渲染为可点击按钮，其余退化为纯文本。
- **思考过程默认折叠**：仅在模型返回推理内容时显示默认折叠的 `<details>`，不回灌至后续上下文，且默认不强行开启慢速深度思考参数。
- **失败 / 中断 / 未联网恢复**：失败与中断支持原地「重试」（使用当前最新游戏记录与当前所选模型）和「编辑重问」（回填输入框）；未联网的已完成回答在元信息栏标注「未联网」，并在伴侣窗口提供低调的「联网重答」入口（调用 `ai.retry` 并附 `forceWebSearch: true`）。
- **陪伴模式**：进入陪伴模式（`.is-passive`）时自动隐藏顶部子工具栏、底部输入框、重试与联网重答按钮，保留纯阅读流。

## 验证入口与边界

- 原生单元测试：CTest 目标 `ai_chat`（`tests/ai_chat_tests.cpp`）、`local_data`（`tests/local_data_tests.cpp`）、`host_policy`（`tests/policy_tests.cpp`）。
- 真实 CEF + WinHTTP SSE 回环双重启验证：

```powershell
./scripts/verify-module11.ps1
```

该脚本使用隔离 Profile 与本机回环 SSE 模拟服务，验证四态流式问答、完整记录与双名注入、来源门控、安全 Markdown、点击来源打开伴侣搜索标签、零来源丢弃与就地重试、跨窗口权限隔离、主界面「记录 / AI 历史」只读同步与删除中断、整机退出保存中断片段且重启不自动续发、条目移除级联清理及零明文密钥泄露。

> **验证边界**：回环模拟测试仅证明原生流式协议、存储、安全边界与界面链路正确，**不代替** DeepSeek、GLM、Qwen、Doubao 四家真实 API 密钥的实网多轮问答验收。
