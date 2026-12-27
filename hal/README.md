# XPDM 回调与离屏操作

[显示 DLL](../driver/display.c) 使用独立的设备链接查找 HAL。真实设备的链接目前为空，未向 XP 声明硬件加速。测试版设备由 [x86 测试夹具](../tests/hal.c) 提供，对应的 CPU 队列和寄存器模型不进入安装驱动。

## DirectDraw

- 驱动管理离屏表面，校验进程、局部和全局对象、身份序号、大小、像素格式、行距及锁状态。RGB565 和 32 位 RGB 的颜色填充、SRCCOPY 和单值源色键走 BCS。等尺寸同表面复制按重叠方向处理。
- 带渲染后端时，为 32 位表面预留偶数行和末尾 64 字节，供采样器读取。缩放复制使用独立的 RCS 批次，按目标矩形生成两片 XYZRHW 三角形。源坐标以整数计算最接近的 binary32，取半像素边界和点采样。只接受不同表面、相同像素格式和无色键的复制，每边最多 4096 像素，单轴放大至多 16 倍。未宣告通用缩放能力。精确落在纹素分界处的取舍及显示效果有待真机核对。
- [DD_BLTDATA](https://learn.microsoft.com/en-us/windows/win32/api/ddrawint/ns-ddrawint-dd_bltdata) 在 Windows 2000 及以后使用单个源、目标矩形。拒绝旧式裁剪列表，忽略保留的 DDROPS 位。未实现桌面呈现或扩展拉伸因子通知。
- [Blt](https://learn.microsoft.com/en-us/windows/win32/api/ddraw/nf-ddraw-idirectdrawsurface7-blt) 接收异步或非等待请求时，若上一笔操作未完成就返回 DDERR_WASSTILLDRAWING。等待模式受后端采样期限约束。每次只允许一组作业在途，未发布时可回退。发布结果不明或映射异常时保留资源，直至所有 DMA 停止且映射可撤销。

[直接回调测试](../tests/test_hal.py)与[DD7 程序回放](../tests/test_ddraw.py)核对填充、普通及色键复制。[缩放测试](../tests/test_stretch.py)检查真实 x86 HAL 生成的状态页、顶点、EU 程序、模拟采样和两条引擎的使用顺序。颜色及覆盖由离线模型求得。

## Direct3D

单个串行适配器使用独立的上下文、资源句柄及私有状态页。命令先复制、解析和验证，所有资源与批次准备完成后再开始[串行提交](../engine/README.md)。[解码范围](../dp2/README.md)和[渲染管线](../gen7pipe/README.md)均为子集。当前尚无完整的 XP 运行库能力协商、通用可编程着色器或设备启动与恢复流程。
