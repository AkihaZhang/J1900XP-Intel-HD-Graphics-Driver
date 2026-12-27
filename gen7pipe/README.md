# Valleyview 固定功能渲染

`j19_pipe.c` 为一个线性 B8G8R8A8 颜色目标生成状态页和 3D 命令，支持单采样、XYZ 或 XYZRHW、漫反射颜色、可选的一层纹理、Alpha 比较、混合、裁剪和可选的 D16 深度缓冲。微程序来自本项目的 [EU 汇编源文件](eu/)。[命令生成和同步](../engine/)负责设置基址、URB、缓存和完成记录。当前安装包没有启用 GPU 提交。

DirectDraw 的 16 位点采样缩放使用 [Valleyview 卷 7](https://cdrdv2-public.intel.com/690890/intel-os-gfx-prm-vol7-3d-media-gpgpu.pdf#page=54) 中的 B5G6R5_UNORM。纹理与目标一同设为格式号 256（另对照 Mesa 22.3.6 的 `src/intel/isl/isl.h`），采样的 Alpha 为 1。限制为相同格式的两片屏幕坐标三角形，禁用混合、深度、线性过滤和可编程着色器。已离线核对颜色通道、16 位行距、采样保护区和目标矩形。硬件采样与量化结果仍待验证。

## D16 深度缓冲

- 仅使用与颜色目标尺寸一致的 D16_UNORM。每块 128 字节 × 32 行，按 Y 平铺。宽度以 64 个像素向上取整，行数以 32 向上取整。分配需要单独的可写 GGTT 区间，不能与目标、纹理、命令或完成页重叠。尺寸保守限制在每边 4096 像素。
- 处理创建设备和设置目标时的深度表面、DP2 41 的成对绑定、85 的独立颜色绑定以及 86 的深度绑定与解除。每个事件保存自己的目标和深度引用。整次请求成功后才更新上下文。活动作业用过的资源保留至完成或安全停止。
- 八种 Z 比较函数都可编码。SF 和深度缓冲状态使用相同格式。禁写时同时关闭两处深度写入。禁用深度时恢复空深度表面。普通 DirectDraw 锁定、色键和颜色复制不能操作深度表面。
- 深度清除或同时清除颜色和深度时，为裁剪后的每个矩形生成两个预变换三角形，比较设为 ALWAYS。只清除深度时关闭颜色写入。仅清颜色仍走 BCS。未实现模板、HiZ、多采样与可锁定深度格式。
- [深度测试](../tests/test_depth.py) 用编译出的 x86 HAL 和独立 CPU 模型核对绑定、交叠、写入开关和跨块清屏。[独立解码](../tests/check_genxml.py) 从生成的批次核对字段。物理内存地址变换、像素覆盖、缓存可见性和 D16 舍入仍需在 0F31 上测试。

依据包括 Intel [Valleyview 第 2b 卷第 37–42 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=37)、[SF 格式](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=137)、[深度比较和写入](https://cdrdv2-public.intel.com/690878/intel-os-gfx-prm-vol2-cmd-ref-structures.pdf#page=95)、[平铺布局](https://cdrdv2-public.intel.com/690888/intel-os-gfx-prm-vol5-memory-views.pdf)，以及微软 [DP2 深度绑定](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2setdepthstencil)和[格式枚举](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dformat)。

## 第零级纹理混合

在有二维纹理的固定功能绘制中，RGB 和 Alpha 分别处理 [SELECTARG1、SELECTARG2、MODULATE、ADD 和 SUBTRACT](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dtextureop)。输入取纹理或漫反射颜色。第零级的 [CURRENT 等同于 DIFFUSE](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dta)。允许两个参数相同，减法保持顺序，运算结果限制在 0 到 1 之间。尚不处理多级组合、参数修饰符、常量颜色或多层 MIP。

[EU 指令表](eu/stage_ops.asm)由 Mesa 工具以 Bay Trail 为目标离线汇编。驱动在固定采样和写回之间选择四条指令，前三条负责 RGB，第四条负责 Alpha。只有驱动提供的 11 种表达式可以入选。运行时没有原始 EU 指令入口。原有两种调制程序保留原始字节。

[组合测试](../tests/test_combine.py)从编译出的 x86 HAL 取回状态页，运行独立的 SIMD8 指令模型，对照输入表达式计算 121 种组合与 45 组参数变体。另测提交前遇到无效操作或参数的回滚。该测试不执行实体 GPU。

## ps_2_0 向量程序

[DP2 前端](../dp2/README.md)把受支持的字节码转换为短向量指令。发射前再次检查每个寄存器的读写和有效范围。g12 到 g15 来自颜色插值。g16 到 g63 对应十二个临时向量。常量从 g64 开始。如果目的寄存器也是重排后的源，使用 g80 到 g111 的八组备用寄存器依次保留新值。这让同一条指令的四个分量都读取旧向量，后续指令再使用新结果。最后一次移动写入 g124 到 g127。采样器和唯一的渲染目标写回消息固定。

[指令模板](eu/ps_alu.asm)支持 MOV、ADD、SUB、MUL 及其饱和形式。SUB 使用第二源取负的加法实现。每个写入的分量使用一条 SIMD8 指令。源重排与部分写入组合时逐分量跟踪寄存器，未写入的分量保留原值。算术模板只设置通用寄存器编号和源取负位。[常量模板](eu/ps_imm.asm)还填入通过检查的单精度立即数。带采样的最长程序占用 0x440 至 0x6ff，后面紧挨 0x700 的纹理状态。单三角形且程序在 0x600 前结束时使用 0x600 的顶点区。长程序或多三角形使用 0x800 的顶点区。两种布局都适配原有的 4 KiB 状态页。

MAD 将乘积暂存于 g113，再加上第三个源。LRP 先在 g112 计算后两个源的差，乘以第一个源，再加第三个源。只有最后一次加法可饱和。每个写入分量分别占用两条或三条 SIMD8 指令。程序使用分开的乘、加操作，浮点误差需要硬件对照。

DP3 和 DP4 使用 g112 和 g113 暂存每个像素的乘积及累加值。SIMD8 的八个通道各对应独立像素，使用逐分量乘法与加法，最终再按掩码复制和饱和。程序在发射前计算实际指令条数，包括点积展开、分量写入和常量装载，超过 36 条算术指令则拒绝创建。测试核对了正好用满和超出一条的边界，浮点舍入仍待硬件校验。

设置 `J19_MESA_TOOLS` 为含有 Mesa i965_asm 和 i965_disasm 的目录后运行 `python verify.py`，可额外对照根据测试向量单独生成的汇编结果。普通测试默认运行独立的指令解释器和像素计算模型。支持上述小程序不代表满足 [Shader Model 2.0 的完整要求](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx9-graphics-reference-asm-ps-registers-ps-2-0)。驱动未向 XP 宣告该能力。

## vs_2_0 位置变换

每次绘制按 oPos 分量顺序保存四个常量向量。[带纹理](eu/matrix_tex_vs.asm)与[纯颜色](eu/matrix_vs.asm)程序使用 g1、g2 传递 64 字节矩阵，g3 起接收顶点。位置 MOV 路径不上传矩阵，复用只复制属性的顶点程序。与 XYZRHW 屏幕坐标绘制分开配置裁剪和视口变换。旧的固定功能 WVP 路径继续使用六个常量寄存器。
