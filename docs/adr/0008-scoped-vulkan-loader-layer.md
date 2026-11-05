# Vulkan 通过按已确认程序启用的官方 Layer 接入

2026-11-05，本轮用户确认接受当前用户范围的 Vulkan Loader 配置，并接受首次启用前已初始化 Vulkan 的游戏正常重启一次；之后宿主可重开并连接已驻留的 Layer。沿用现有 C++／CEF 离屏画面、共享通道和输入租约，Vulkan Layer 在实例、设备、队列、Win32 surface 和交换链创建时保存所属关系，由正常宿主的受控接入流程启用绘制。仅拦截 `vkQueuePresentKHR` 无法从标准接口恢复此前未记录的设备与交换链关系，因而不把它包装成任意已有 Vulkan 进程都能热接入。

采用 LoaderSettings 的 `settings_array`／`app_keys`，只对已导入且实际识别或由玩家确认的程序启用显式 Layer；不注册一个先加载到所有 Vulkan 程序、再在 DLL 内过滤的全局隐式 Layer。程序路径按 Loader 要求保留实际大小写；Steam 安装目录不是扫描全部 exe 的注入白名单。首次识别会记住实际程序，为下次正常启动准备配置，启动入口不改成直接执行 exe。

有既有可写用户配置时，新增仅针对目标程序的专属段，复制该程序原生效段的其他设置；原条目、日志、驱动及 Layer 控制保持，并备份原文。原列表有意排除的其他层不重新启用；只有原来没有列表时加入正常发现占位。移除游戏只撤销本软件添加的段，不覆盖回整份旧备份。多份有效配置、系统级配置冲突或不可写配置会明确报错，DXGI 路径继续工作，不抢占原注册值。

图形提交消费游戏原有等待信号，再以伴侣完成信号交给原 Present，保留多交换链、`pNext` 与 `pResults`；设备及交换链销毁回收自己的资源，宿主断开使帧代数缓存失效，避免重连时显示旧内容。当前绘制使用具备图形能力的呈现队列；独立的仅呈现队列、受保护交换链及真正独占全屏的实际游戏适配分别保留验证范围，不更改保护设置。

Vulkan WSI 可能在内部调用 DXGI，因此两条后端同时保留，使用线程内的实际呈现调用链避免重复绘制及接口误识别；不根据进程中是否加载某个图形库或创建过某个交换链，就停用另一个后端。

依据：[Khronos LoaderSettings](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.357/docs/LoaderSettingsFile.md)、[设置解析与程序匹配](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.357/loader/settings.c)、[Layer 生命周期及内部 dispatch 对象](https://github.com/KhronosGroup/Vulkan-Loader/blob/v1.4.357/docs/LoaderLayerInterface.md)、[Present 等待信号](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html)。
