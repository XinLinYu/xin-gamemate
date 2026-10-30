# 游戏内候选列表通过原生覆盖呈现

2026-10-30，用户确认必要时由伴侣在游戏画面中绘制输入法候选列表，保留所选 Windows 输入法的组词与选词能力，不要求复刻搜狗等输入法的皮肤。用户随后提供普通显示模式中原生候选不可见的实际反例，因此可读取的 TSF／IMM 候选统一通过原有覆盖组件呈现，不再仅按独占全屏判断。绘制与命中检测采用同一游戏坐标、快照与 DPI；宽度以当前页最长候选的实际字宽计算，不采用固定最小宽度。

不为候选显示强制启用只接纳 UI-less 服务的线程模式，也不改变游戏的 COM apartment 或替换输入法，以免排除不支持该模式的第三方服务。可读取但没有鼠标行为接口的服务保留其标准键盘选词；无法读取的候选界面保留输入法原有界面。自绘路径不改动游戏系统 caret，避免触发游戏的输入上下文重置。微软拼音、第三方输入法和真实独占全屏的验证结果分别记录在[伴侣窗口说明](../COMPANION-WINDOW.md)。

依据：[UI-less 模式的输入服务要求](https://learn.microsoft.com/en-us/windows/win32/tsf/uiless-mode-overview)、[TSF 候选 UI 通知](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfuielementsink-beginuielement)、[IMM 候选列表](https://learn.microsoft.com/en-us/windows/win32/api/imm/nf-imm-immgetcandidatelistw)。
