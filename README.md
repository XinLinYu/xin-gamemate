<p align="center">
  <img src="docs/assets/xingamemate-logo-with-text.png" alt="XinGameMate 心霖游戏伴侣" width="280" />
</p>

# Xin GameMate

当前版本：`v0.1.2-alpha`。

Windows 11 游戏伴侣。产品范围见 [软件设计](WORKSPACE-DESIGN.md)，开发按 [待办清单](docs/DEVELOPMENT-PLAN.md)逐项推进。

当前已实现 C++ / Win32 桌面宿主、CEF 沙箱与生命周期、受控宿主通信，以及浅色游戏库主界面。支持本机 Steam 游戏扫描与勾选导入、程序或快捷方式手动添加、搜索和来源筛选、封面网格／紧凑列表切换、本机 SQLite 保存，以及设置与托盘操作。点击“打开游戏”按保存的正常入口提交启动请求，并唤出对应条目的桌面伴侣。

主窗口采用应用内窗口控制与品牌标题，支持最小化、最大化／还原、拖动和边缘缩放。来源与视图切换保持内容位置稳定，弹窗提供进出过渡，设置下拉采用统一主题，操作结果使用右上角悬浮 Toast。关闭主界面时可询问、隐藏到托盘或彻底退出，并支持记住选择。

开发自查已通过完整构建、69 项宿主策略、22 项游戏库、94 项真实 CEF 界面及 18 项 Win32 消息检查。界面与启动联动使用隔离测试数据及系统程序验证；真实 Steam 游戏、游戏内覆盖、运行识别，以及记录编辑、攻略、视频和 AI 的完整业务仍按后续模块推进。各模块状态和人工验收边界见[开发清单](docs/DEVELOPMENT-PLAN.md)。

## 构建

需要 Windows 11 x64、PowerShell 7、Node.js 22.12+（本机验证版本 24.18.0）、Visual Studio 2022 C++ Build Tools、Windows SDK 和 CMake 3.21+。脚本可以发现 Visual Studio 自带的 CMake。

在项目根目录的 PowerShell 7 中运行：

```powershell
./scripts/build.ps1
```

首次执行会下载已固定版本的官方 CEF 最小发行包、校验发布方 SHA-1，并使用 `npm ci` 安装锁文件中的界面依赖。CEF 放在 `.deps/`，构建输出放在 `out/`。完整构建成功后的运行入口为：

```text
out/build/windows-x64/app/Release/XinGameMate.exe
```

必须保留该入口旁的宿主 DLL、CEF 运行文件、`locales/`、`ui/` 和 `licenses/`。它是本步的开发运行目录，安装包与签名交付属于模块 12。运行不依赖 Node.js、Vite 开发服务器或另装浏览器。

已经准备好依赖后，也可以直接使用标准入口：

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64
ctest --preset windows-x64
```

CEF 最小包只含 Release，当前预设相应只构建 Release。工程及安全边界详见 [工程基础说明](docs/ENGINEERING-FOUNDATION.md)。
