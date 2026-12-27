# DirectDraw 7 离屏验证

在装有当前显示驱动的本地 XP 桌面，于可写目录运行 `j19dd7.exe`。结果写入 `j19dd7.txt`，已有同名文件时编号。程序不切换模式、不写主表面、不联网。

- 从系统目录载入 ddraw.dll，使用 [DirectDrawCreateEx](https://learn.microsoft.com/en-us/windows/win32/api/ddraw/nf-ddraw-directdrawcreateex) 的 DDCREATE_HARDWAREONLY，读取 [GetCaps](https://learn.microsoft.com/en-us/windows/win32/api/ddraw/nf-ddraw-idirectdraw7-getcaps) 的硬件栏，要求 BLT 和颜色填充。
- 请求两块 64×64 的离屏视频表面，明确排除系统内存回退。支持 RGB565 和 32 位 RGB 掩码。先在源表面填充绿色区域，再复制到品红背景的另一表面。锁定读取，按报告的行距比较全部 4096 个 RGB 像素。如果硬件报告支持 RGB 源色键，增加一次透明复制并重新比较全部像素。未报告该能力时记录 SKIPPED。忙状态有限次重试，无法抢占卡住的驱动调用。
- 当硬件的 [DDCAPS](https://learn.microsoft.com/en-us/windows/win32/api/ddraw/ns-ddraw-ddcaps_dx7) 同时报告 BLTSTRETCH 和 X、Y 两轴放大（含整数倍）时，检查 `stretch2x_point`。复制 24×24 到 48×48，不带色键标志，蓝色边缘必须保留。另核对绿色内部和矩形外的品红背景。本项严格匹配点采样，其他滤波造成的差异也会记为 INCOMPLETE。跳过本项不会改变前两项的结论。
- 返回 0 代表目标平台、设备和像素满足候选条件。1 代表目标测试未完成，2 为其他或可疑环境，3 为设备创建、运行环境或日志错误。当前 GDI 驱动未在实际设备开放 DirectDraw HAL，不预期得到候选通过。

硬件请求标志和读回相符仍不能排除包装层或驱动内部软件实现。最终验证要求目标引擎的独立完成记录。离线测试在模拟器中执行真实 EXE，将其 Blt 参数分别交给 [DD 计划器](../ddraw/j19_dd.c)和 [HAL 回调](../hal/README.md)，用两套 CPU 模型核对读回的图像。没有硬件执行。

`tests/test_ddraw.py` 在专用模拟运行库中另行提供测试用缩放标志。根据 x86 后端写入的 BCS 和 RCS 命令，核对 10 次提交，三轮各检查 4096 个像素。真实驱动没有新增能力声明。
