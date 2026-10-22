# 模块 01：工程基础与桌面宿主

实施日期：2026-10-20 至 2026-10-21。本次用户明确授权按文档开始开发并完成第一步，替代此前文档中的“暂不编码”阶段限制。范围以开发清单模块 01 为准。

## 固定工具链与依赖

| 部分 | 当前固定值 |
| --- | --- |
| 运行目标 | Windows 11 x64；其他架构未验证 |
| 原生工具链 | Visual Studio 2022 / v143，C++20，静态 MSVC CRT `/MT` |
| 本机工具链证据 | MSVC 19.40.33813、Windows SDK 10.0.22621.0、CMake 3.28.3、PowerShell 7.6.6 |
| CEF | 152.0.14+g8a0b5b9+chromium-152.0.7977.167，官方 windows64 minimal |
| 界面 | React / React DOM 19.3.1、TypeScript 7.0.2、Vite 8.3.4、React 插件 6.1.2 |
| 图标 | Lucide React 1.60.0 用于功能图标；正式无文字 Logo 用于应用界面、启动器、窗口与托盘 |
| 构建运行时 | 本机 Node.js 24.18.0、npm 11.16.0；成品运行不需要它们 |

CEF 来源、版本及发布方校验值固定在 `cmake/cef-version.json`；前端所有直接依赖固定精确版本，完整依赖图与完整性值由 `ui/package-lock.json` 管理。本步不提前添加 SQLite、DPAPI、覆盖或 AI 依赖。

## 构建和进程生命周期

`scripts/build.ps1` 准备依赖后，使用 CMake 的配置、构建及 CTest 入口。CMake 构建 React 静态资源、官方 `libcef_dll_wrapper` 和宿主 DLL，通过正常构建回调复制运行文件与许可证。此前本机安全软件阻止运行文件和测试程序，用户处理警告后，完整运行目录暂存及 CTest 均已通过；工程没有修改系统防护配置。

根据 [CEF Windows 沙箱说明](https://chromiumembedded.github.io/cef/sandbox_setup.html)，M138 起使用其预编译 bootstrap，宿主编译为 DLL 并导出 `RunWinMain`。分发时将同一发行包的 `bootstrap.exe` 复制为 `XinGameMate.exe`，由它加载 `XinGameMate.dll`，并将沙箱参数传给 `CefExecuteProcess` 和 `CefInitialize`。不设置 `no_sandbox` 或独立子进程入口，运行所需延迟加载设置沿用 CEF 官方 CMake 宏。

正式品牌资源中，`ui/src/assets/xingamemate-icon.png` 为已选无文字原图，`native/resources/xingamemate.ico` 包含其 16、20、24、32、40、48、64、128、256 像素透明图标。CMake 暂存 bootstrap 后，通过 `scripts/set-app-icon.ps1` 将图标写入产物的资源 101，窗口和托盘按系统 DPI 加载对应尺寸；固定依赖原件保留不变。此资源定制沿用 CEF 支持的 bootstrap 扩展方式。带文字原图位于 `docs/assets/xingamemate-logo-with-text.png`，由 README 相对引用，用于未来 GitHub 仓库页面。

子进程先进入 `CefExecuteProcess`，在此之前不创建主窗口、托盘或数据目录。浏览器进程初始化后创建 Win32 主窗口和嵌入的 Alloy 浏览器，使用 CEF 主线程消息循环。关闭请求经过 `CloseBrowser(false)`，`DoClose` 标记允许关闭；后续 `WM_CLOSE` 通过 `TryCloseBrowser()` 放行原生窗口销毁。在 `WM_DESTROY` 清理托盘，在 `OnBeforeClose` 释放浏览器和消息路由并退出循环，再调用 `CefShutdown`。

重复启动由 CEF 的进程单例回调恢复已有主窗口。标题栏关闭默认询问隐藏、退出或取消；托盘菜单可恢复和彻底退出。托盘不可用时拒绝隐藏，Explorer 重建托盘后重新注册；托盘不可恢复时重新显示主窗口。记住关闭选择及其设置页留在模块 06，由同一窗口关闭入口扩展。

## 本地界面与受控通信

应用主文档为 `https://app.xin-gamemate.invalid/index.html`，由可信界面的 CEF RequestContext 专用 scheme handler 从程序旁的 `ui/` 读取。没有本地 HTTP 服务，也不使用可任意读取本机路径的 `file://` 页面。资源只允许入口文档与 `assets/` 下规定扩展名的静态文件，拒绝编码路径、父目录、其他来源、非 GET 请求及超出资源目录的文件。

应用 CSP 仅允许本地脚本、样式、字体和图片，禁用联网、iframe、对象、表单与嵌入。宿主另外阻止本界面跳转外站、弹出窗口、下载、外部协议及媒体/网站权限请求。不会通过全局关闭跨域检查或沙箱来让本地资源工作。

消息经过官方 `CefMessageRouter` 的异步请求与响应。原生创建时通过 `extra_info` 标识可信浏览器；本机接口只向这个浏览器中精确来源的主框架注入。浏览器进程再检查对应浏览器身份、主框架、当前文档来源、非持久请求、256 字节长度限制、JSON 字段类型、协议版本和操作白名单。

```json
{"version":1,"method":"app.info"}
```

当前只开放 `app.info`、`window.hide`、`window.show`、`app.quit`，不接受额外参数。状态查询不返回用户目录、文件内容或环境变量。无任意脚本、文件、命令、URL 打开或凭据接口。前端通过 React 状态与错误边界呈现加载、失败和重试，宿主对界面初始化超时与进程故障提供重新加载或退出。

后续外部网页必须使用独立的 Client 和共享网页 RequestContext，不注册此本地资源 handler，不挂载消息路由处理器；即使页面伪造消息，本步的来源与浏览器校验仍拒绝。网页共享 Profile 和游戏条目资料的既有归属规则不改变。真实外站、登录与视频行为属于模块 08/09，当前不声称已验证。

## 目录、日志和分发条件

正常运行使用 `%LOCALAPPDATA%/XinGameMate/`，当前只保存 `logs/host.log`、`logs/cef.log` 和 `cef/ui/` 浏览器运行资料；与程序目录分离。`host.log` 只记录重要状态及数值错误码，不记录请求 JSON、任意 URL、用户输入、对话或密钥。后续业务存储统一在模块 03 接入。

常规启动关闭 Chromium 命令行功能配置，不开放远程调试。仅显式开发测试模式 `--gamemate-test` 配合 `--gamemate-debug-port` 时启用 DevTools，并可通过绝对路径 `--gamemate-data-dir` 使用隔离资料；这些参数不用于成品快捷方式。

运行目录包含相同版本的 bootstrap、宿主 DLL、CEF 核心库、辅助 DLL、快照、资源包、本地化资源和前端静态资源。暂存 CEF、React、React DOM、Scheduler、Lucide、Vite 的许可证；Chromium 第三方声明在 CEF 的 `about:credits` 资源中提供，最终安装交付时一并整理可查阅入口。CEF 标准构建的实际媒体、专有编码、DRM 能力及相应分发条件仍须在视频模块单独核实；当前没有修改媒体编译选项，也不据此承诺视频支持。签名、安装、独立机器验证和正式交付均留在模块 12。

## 验证记录

截至 2026-10-21：Windows 11 build 26300 本机的宿主 DLL 和官方 CEF wrapper 已编译链接通过，前端 TypeScript 检查与 Vite 生产构建通过。浏览器预览确认未连接宿主时显示实际错误、禁用隐藏并允许重试，640×460 与 390×844 无横向溢出，控制台未捕获错误；这只证明前端独立预览，未替代 CEF 宿主验证。

用户已确认处理安全软件警告。完整构建与 CTest 已通过，`policy_tests.cpp` 的 38 项策略检查通过。真实 CEF 宿主的 22 项集成检查通过，包括本地 React 就绪、宿主通信往返、非法请求拒绝、外站与弹窗阻止、托盘可用、窗口隐藏/恢复及正常关闭。曾通过实际 Win32 界面确认主窗口显示、标题栏询问和取消后继续使用；系统托盘菜单鼠标操作与最终视觉验收仍由用户人工核对，不计作自动检查通过。

最终退出证据位于 `out/verification/shutdown-test.json`：测试主进程 PID 32456，包含主进程的 8 个测试进程全部结束，退出码为 0，残留进程为 0，窗口仅销毁一次。完整状态日志为 `out/verification/profile-close-final-20261021/logs/host.log`，依次包含 `browser.close_ready`、`window.close_received code=1`、`window.destroyed`、`browser.closed`、`cef.message_loop_exited`、`cef.shutdown_started` 和 `app.shutdown_complete`。以上证据来自正常退出，未使用强制终止代替验收。

## CEF 关闭问题定位与修复

复现时已经发出 `app.quit`，CEF 也已经调用 `DoClose` 并发送第二次 `WM_CLOSE`，但宿主使用的 `IsReadyToBeClosed()` 仍返回 false，关闭消息因而被再次拦住。固定版本的[基础实现](https://github.com/chromiumembedded/cef/blob/8a0b5b99fd4aac7e353f847685be05577298970c/libcef/browser/browser_host_base.cc#L462)检查 Blink 页面卸载状态，而 [Alloy 的 TryCloseBrowser](https://github.com/chromiumembedded/cef/blob/8a0b5b99fd4aac7e353f847685be05577298970c/libcef/browser/alloy/alloy_browser_host_impl.cc#L298)检查浏览器销毁状态；实际复现中二者没有同时变为可关闭。该结论同时依据固定版本源码和关闭阶段日志，不将一次接口返回推广为所有 CEF 版本的行为。

修复采用其官方标准流程：`DoClose` 标记关闭已获准，后续父窗口消息调用 `TryCloseBrowser()` 并允许 `DefWindowProc` 销毁窗口；`OnBeforeClose` 不再递归销毁正在销毁的父窗口。保留页面卸载回调、消息路由取消、CEF 沙箱和正常进程生命周期，未使用强杀、超时强退或提前调用 `CefShutdown`。

回归用例已加入 `tests/smoke-host.mjs`：实际发送 `app.quit`，要求真实 CEF 目标关闭，关闭超时则测试失败。进程退出码、子进程残留、窗口销毁次数及最终日志另以真实进程和日志核验，结果如上。

安全策略用例位于 `tests/policy_tests.cpp`，针对来源伪装、路径穿越和未开放操作。解除实际运行阻碍后，先执行 `ctest --preset windows-x64`；再启动完整构建的入口并使用隔离开发参数，例如：

```powershell
$exe = Join-Path $PWD 'out/build/windows-x64/app/Release/XinGameMate.exe'
$data = Join-Path $PWD 'out/verification/profile'
Start-Process -FilePath $exe -ArgumentList @('--gamemate-test', '--gamemate-debug-port=9229', ('--gamemate-data-dir="' + $data + '"')) -WindowStyle Hidden
node tests/smoke-host.mjs 9229 out/verification
```

`smoke-host.mjs` 通过真实 CEF 的测试端口验证界面就绪、通信往返、非法请求拒绝、外站/弹窗阻止、窗口隐藏/恢复、布局及退出，并保存 JSON 和截图。脚本会主动退出该测试实例；原生标题栏和系统托盘的人工操作应另开常规实例核对。常规运行不附加这些测试参数。真实游戏、覆盖、外站登录和视频能力不由本步检查证明。

官方依据复核于 2026-10-20：[CEF 官方构建索引](https://cef-builds.spotifycdn.com/index.json)、[CEF 生命周期与消息路由](https://chromiumembedded.github.io/cef/general_usage.html)、[React 客户端构建](https://react.dev/learn/build-a-react-app-from-scratch)、[Vite](https://vite.dev/guide/)、[Lucide React](https://lucide.dev/guide/react)。原生构建要求与分发文件另外对照所下载固定版本的 `README.txt`、`CMakeLists.txt` 及头文件核实。
