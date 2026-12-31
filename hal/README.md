# XPDM 回调与离屏操作

[显示 DLL](../driver/display.c) 使用独立的设备链接查找 HAL。真实设备的链接目前为空，未向 XP 声明硬件加速。测试版设备由 [x86 测试夹具](../tests/hal.c) 提供，对应的 CPU 队列和寄存器模型不进入安装驱动。

## DirectDraw

- 驱动管理离屏表面，校验进程、局部和全局对象、身份序号、大小、像素格式、行距及锁状态。RGB565 和 32 位 RGB 的颜色填充、SRCCOPY 和单值源色键走 BCS。等尺寸同表面复制按重叠方向处理。
- 带渲染后端时，为 RGB565 和 32 位表面预留偶数行和末尾 64 字节，供采样器读取。缩放复制使用独立的 RCS 批次，按目标矩形生成两片 XYZRHW 三角形。源坐标以整数计算最接近的 binary32，取半像素边界和点采样。只接受不同表面、相同像素格式和无色键的复制，每边最多 4096 像素，单轴放大至多 16 倍。16 位配置可将 `urb_kb` 留为零，只提供 BCS 路径。开启 16 位缩放也不创建 D3D 上下文、不接入 D3D 缓冲或捕获回调。未宣告通用缩放能力。精确落在纹素分界处的取舍及显示效果有待真机核对。
- [DD_BLTDATA](https://learn.microsoft.com/en-us/windows/win32/api/ddrawint/ns-ddrawint-dd_bltdata) 在 Windows 2000 及以后使用单个源、目标矩形。拒绝旧式裁剪列表，忽略保留的 DDROPS 位。未实现桌面呈现或扩展拉伸因子通知。
- [Blt](https://learn.microsoft.com/en-us/windows/win32/api/ddraw/nf-ddraw-idirectdrawsurface7-blt) 接收异步或非等待请求时，若上一笔操作未完成就返回 DDERR_WASSTILLDRAWING。等待模式受后端采样期限约束。每次只允许一组作业在途，未发布时可回退。发布结果不明或映射异常时保留资源，直至所有 DMA 停止且映射可撤销。

[直接回调测试](../tests/test_hal.py)与[DD7 程序回放](../tests/test_ddraw.py)核对填充、普通及色键复制。[缩放测试](../tests/test_stretch.py)检查真实 x86 HAL 生成的状态页、顶点、EU 程序、模拟采样和两条引擎的使用顺序。颜色及覆盖由离线模型求得。

## Direct3D

单个串行适配器使用独立的上下文、资源句柄及私有状态页。命令先复制、解析和验证，所有资源与批次准备完成后再开始[串行提交](../engine/README.md)。[解码范围](../dp2/README.md)和[渲染管线](../gen7pipe/README.md)均为子集。当前尚无完整的 XP 运行库能力协商、通用可编程着色器或设备启动与恢复流程。

## 离屏提交后端

[j19_owner](j19_owner.c) 把上述两套回调接到同一组 [DMA 分配](../gtt/j19_pool.c)、[GGTT 映射与命令环](../engine/j19_window.c)。它编进显示 DLL，目前只有测试夹具能提供所需的平台接口。没有用户可调用的开关或任意地址映射接口。

1. 平台须独占设备并串行化所有回调，提供完整 BAR、空闲证明、低于 4 GiB 的连续 DMA 授权、独立的同等大小暂存区、进程与事件服务。映射和所有权必须保持至关闭成功。不能把固件帧缓冲区或未确认的 RAM 当作这些资源。
2. 准备阶段建立完成页、两条命令环和两张硬件状态页。平台负责电源、初始上下文和两个引擎的启动。只有空环和寄存器核对通过，才能建立设备链接。
3. 表面锁定只允许映射暂存区的独立整页。锁定前清零填充和矩形以外区域，解锁时先同步撤销映射，随后仅写回可写矩形。顶点与索引先读入私有快照，原缓冲不安装 GPU 页表项。深度表面不可锁定。
4. 按[系统内存上传](../dp2/README.md)的接口，通过平台捕获服务取得当前源矩形。用户虚拟地址和应用内存页均不能写入命令或 GGTT。
5. 上传并回读所有 RCS 批次后才发布第一笔作业。BCS 命令在提交前按受控分配重新编码对照。完成时核对 HEAD、序号和设备代次。等待受剩余时限约束，故障保留资源，确认 DMA 停机并回收映射后才能释放。

[独立 x86 测试](../tests/test_owner.py)使用[模拟平台](../tests/owner.c)，以新的 PE 映像运行每个实例。测试从模拟 GGTT 找到实际的批次、命令和完成写入地址，注入模拟回执和 HEAD。D16 场景的像素与深度由 CPU 参考模型检查。安装包不包含模拟平台、回执生成或 CPU 参考模型。

## 系统内存读回

[j19_exchange.c](j19_exchange.c) 对 [DdBlt](https://learn.microsoft.com/en-us/windows/win32/api/ddrawint/nc-ddrawint-pdd_surfcb_blt) 增加一条有条件的路径。只处理一端为本设备管理的离屏表面、另一端为系统内存表面的同步 SRCCOPY。需要显式 WAIT、相同格式和尺寸，支持 RGB565 与两种 32 位 RGB 格式。暂不接受缩放、色键和异步系统内存复制，未宣告通用系统内存加速。

- 上传使用只读暂存页。读回使用独立的可写页，只能作为 BCS 普通复制目标，不能被渲染器或其他复制任务当作源。
- 收到匹配的完成记录后，驱动检查页表、引擎空闲和内存可见性，只把实际像素交给平台的同步写回接口。平台必须复核对象、进程及可写区间。出现超时或丢失所有权时，保留 DMA 分配直至停机，不保存应用目标指针。
- [联调测试](../tests/test_exchange.py) 从模拟 TAIL 写入取得两条环的实际命令，解析 GGTT，重建复制和单个索引绘制场景。图像经上述回读路径送回 x86 测试程序。测试用 CPU 模型仅存在于测试目录。

[GetRenderTargetData](https://learn.microsoft.com/en-us/windows/win32/api/d3d9/nf-d3d9-idirect3ddevice9-getrendertargetdata) 在此回放中由模拟运行库转换为同步复制。XP 运行库是否按这一路径请求回读、应用映射及真实 DMA 读写均未验证。

## Direct3D 9 事件查询

带有命令缓冲区写回服务的离屏后端通过 GetDriverInfo2 的 33、34 号请求枚举一种查询 `D3DQUERYTYPE_EVENT`。没有该服务时返回零种。扩展显示模式数量为零。仍不提供完整 DX9 能力表、DDI 版本或遮挡查询。真实设备没有连接这些回调。

- 每个上下文有八个独立的查询槽，作用域同时受进程和设备代次限制。解码器把 [ISSUE_END](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2issuequery) 对应到同一批命令中此前产生的最后一笔作业。只有提交成功才保存序号。同一查询重新发出后，原先未交付的结果作废。
- 从完成页连续读取相同的序号、代次，并确认对应的 HEAD 到达已发布的 TAIL 后，调度器才更新进度。单次非阻塞轮询最多推进一笔作业。早期的 BCS 事件可以先于后面的 RCS 事件返回。空批次不会生成硬件作业。
- 按[响应头](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2response)和[查询记录](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2responsequery)的约定写入 `BOOL TRUE`。成功时 `dwErrorOffset` 是返回的字节数。空间不足时保留剩余响应，以 RESPONSECONTINUE 请求空命令缓冲区。空缓冲区依然太小则返回 DDERR_MOREDATA，避免无进展地反复请求。
- 平台服务独立核实当前进程、命令表面的可写范围和实际容量，不能把输入字节数当作整个缓冲区大小。写回异常可能发生在作业已经提交之后，必须停止该设备的新提交。当前仅[模拟平台](../tests/owner.c)提供此服务。实际 XP 运行库的轮询、分段响应和非零起始偏移仍待核对。

[分组测试](../dp2/test_query.c)按不同三角形数量和未对齐地址核对作业边界。[x86 测试](../tests/test_query.py)覆盖交错引擎、记录迟到、多个上下文、重复发出、删除、返回区边界、超时和停机。完成页、系统对象和寄存器均为模拟数据。

## 私有后端格式枚举与创建契约

以下仅总结离线测试映像（`hal.pe`、`owner.pe`）中 `GetDriverInfo2`（`DDPF_D3DFORMAT`）与 `CanCreateSurface`/`CreateSurface` 的一致性和拒绝边界，**不代表 Windows XP 运行库已接受该 HAL 或格式表**：

| 枚举索引 | FourCC | `dwOperations` | 实际创建接受（标准像素描述） | 明确拒绝 |
|---|---|---|---|---|
| 0 | `22`（`X8R8G8B8`） | `0x4009`（`TEXTURE \| OFFSCREEN_RENDERTARGET \| OFFSCREENPLAIN`） | `TEX`、`RT`、`TEX_RT`、普通离屏 `0x4040`（`DDPF_RGB`，32 bpp，A 掩码为 0） | 原始 `DDPF_D3DFORMAT`、非零 A 掩码、错误 RGB 掩码、非零 `dwFourCC` |
| 1 | `21`（`A8R8G8B8`） | `0x0009`（`TEXTURE \| OFFSCREEN_RENDERTARGET`） | `TEX`、`RT`、`TEX_RT`（`DDPF_RGB \| DDPF_ALPHAPIXELS`，`A=0xFF000000`） | 普通离屏 `0x4040`（未声明 `OFFSCREENPLAIN`）、原始 `DDPF_D3DFORMAT`、错误 A 掩码 |
| 2 | `80`（`D16`） | `0x00C0`（`ZSTENCIL \| ZSTENCIL_WITH_ARBITRARY_COLOR_DEPTH`） | `Z16`（`0x24000`，可选 `DDSCAPS_LOCALVIDMEM`，`DDPF_ZBUFFER` 16 位 `Z=0xFFFF`） | 原始 `DDPF_D3DFORMAT`、缺失 `DDSD_PIXELFORMAT`、模板标志/掩码、24/32 位或错误 Z 掩码、与 `RT`/`TEX`/`OFFSCREENPLAIN` 混用 |

- 交错发送 `DX_VERSION` 通知（`0x700`、`0x800`、`0x900` 及不支持值）不会改变格式计数、回调表或查询枚举。
- `DDCAPS_3D` 仍未声明；`CAPS8`（1）、`CAPS9`（16）、`DDI_VERSION`（35）继续返回 `DDERR_CURRENTLYNOTAVAIL`。
- `hal.pe`（无 `reply` 接口）返回 `QUERY_COUNT=0`，`owner.pe`（有 `reply` 接口）返回 `QUERY_COUNT=1`（`D3DQUERYTYPE_EVENT`）。
- 对应回归见 [test_d3dhal.py](../tests/test_d3dhal.py)、[test_depth.py](../tests/test_depth.py) 和 [test_query.py](../tests/test_query.py)。
