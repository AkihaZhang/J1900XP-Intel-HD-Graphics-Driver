# Valleyview Gen7 三角形命令片段

`j19_draw_encode` 将 `j19_dp2_decode` 解出的一组三角形顶点转换为 **17 个命令字和 48 字节顶点数据**。两部分分别保存在普通内存中。它不访问设备，不上传顶点，不构造完整批次，不提交指令，也不产生图像。**这些字不能直接送进 GPU。**

## 数据布局

下表以 FVF `XYZ | DIFFUSE`（0x042）为例。三个坐标按 IEEE-754 单精度位模式保存，拒绝 NaN、无穷值和非零 RHW。每个顶点前 12 字节依次为小端 X、Y、Z。最后 4 字节把 D3DCOLOR 的数值 `0xAARRGGBB` 转成内存顺序 R、G、B、A。这样顶点取数单元可以直接按 `R8G8B8A8_UNORM` 读取各分量。

| DWORD 索引 | 指令 | 编码内容 |
|---|---|---|
| 0–4 | 3DSTATE_VERTEX_BUFFERS | VB0 按顶点顺序读取，步长 16 字节，更新起止地址。末地址等于起始地址加 47，包含最后一个有效字节。 |
| 5–9 | 3DSTATE_VERTEX_ELEMENTS | 偏移 0 取 XYZ，第四分量补浮点 1。偏移 12 取 RGBA，四个分量转换为归一化浮点值。 |
| 10–16 | 3DPRIMITIVE | TRILIST 顺序访问，从顶点 0 起取 3 个顶点，1 个实例，不使用索引、谓词或间接参数。 |

`j19_draw_fragment.dw` 保存数值形式的 32 位字。`vertices` 是单独的顶点缓冲区数据，不能拼在命令后面作为指令。测试用的线性显存区域从 `0x123000` 开始，区域内偏移 64，因此两个地址字应为 `0x123040` 和 `0x12306f`。该地址只用于离线算例。

### 四种顶点布局

| FVF | 位置 | RGBA 偏移 | UV 偏移 | 步长 | 三角形字节数 |
|---|---|---:|---:|---:|---:|
| 0x042 | XYZ | 12 | — | 16 | 48 |
| 0x044 | XYZRHW | 16 | — | 20 | 60 |
| 0x142 | XYZ | 12 | 16 | 24 | 72 |
| 0x144 | XYZRHW | 16 | 20 | 28 | 84 |

带纹理布局追加一个 R32G32_FLOAT 元素，共 19 个命令字。预变换顶点由 `j19_draw_screen` 处理。XYZRHW 按 float4 读取，保留第四分量用于透视插值。驱动保守地限制 X、Y 各在 ±4096 内，Z 在 [0, 1]，RHW 在 [2⁻¹⁶, 2¹⁶]。输入超限时拒绝整次事务。无纹理时未使用的命令和顶点尾部清零。

屏幕路径不加载 WVP 常量，禁用透视除法和视口变换，同时使用 ACCEPT_ALL 并保留裁剪矩形。见 [Intel VLV 2b 第 29–30 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=30)以及[第 7 卷的 SF 限制](https://cdrdv2-public.intel.com/690890/intel-os-gfx-prm-vol7-3d-media-gpgpu.pdf#page=407)。上述数值是本项目的输入限制。真实的像素覆盖和插值仍要在 0F31 上核验。

## 内存边界和状态要求

- 调用方提供可信的 GPU 线性分配记录，并保证页表、所有权、固定驻留和访问权限有效。输入不得来自应用提供的地址、CPU 指针、VBE 物理地址或 PCI BAR。DP2 的命令偏移和顶点偏移只用于源数据定位，完全不参与 GPU 地址计算。
- 编码器将地址空间限制在前 2 GiB，保留零页，要求分配基址、映射长度及地址空间上限按 4 KiB 对齐，分配内偏移按 16 字节对齐。先用减法验证整段映射，再验证对应顶点子范围。这些限制是本模块的保守选择。代码只能验证数值范围，无法证明实际映射有效。
- 输入快照与输出对象应互不重叠，`capacity_bytes` 至少为 `sizeof(j19_draw_fragment)`。失败时保持输出不变，调用方须丢弃先前结果。VLV 的 MOCS 取 1，启用 L3，CPU 缓存侦听策略由 GTT 条目决定。真正使用前还需确认内存类型、写入可见性和顶点取数缓存失效顺序。
- 模块仅编码顶点布局和图元，未应用 `triangle.state`。要产生正确画面，还需解析完整的 D3D 状态，配置 3D 管线与状态基址、URB、匹配顶点输入及输出布局的 VS、变换矩阵、裁剪与视口、剔除、插值和光栅化、WM/PS、渲染目标、深度及混合状态。GPU 上下文、同步、批次边界、超时和恢复也尚未实现。

## 离线验证

在本目录运行以下命令，无需 GPU 或 Windows。

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror ../dp2/j19_dp2.c ../dp2/j19_ps.c ../dp2/j19_vs.c j19_draw.c test_draw.c -o test_draw
./test_draw
```

测试将带状态和非零起点的 DP2 命令交给实际解码器，逐字比较三条指令，逐字节比较颜色及坐标。随后遍历全部过小输出容量和末页内 0 到 4096 的所有偏移，覆盖地址回绕、无效映射、异常浮点值、格式错误和边界哨兵。通过表示离线数据符合预期，未验证硬件执行。

## 字段依据

- Intel [Valleyview PRM 第 2b 卷，第 9–13 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=9) 给出 3DPRIMITIVE 位域，[第 166–169 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=166) 给出两种状态指令的头和长度规则。
- Intel [第 2d 卷，第 276–281 页](https://cdrdv2-public.intel.com/690878/intel-os-gfx-prm-vol2-cmd-ref-structures.pdf#page=276) 定义 VB 和 VE，包括末地址及分量控制。[第 162 页](https://cdrdv2-public.intel.com/690878/intel-os-gfx-prm-vol2-cmd-ref-structures.pdf#page=162) 说明 Valleyview 的内存对象控制字段。
- Intel [第 7 卷，第 309–310 页](https://cdrdv2-public.intel.com/690890/intel-os-gfx-prm-vol7-3d-media-gpgpu.pdf#page=309) 列出 VF 支持的输入格式与分量顺序。
- Mesa 22.3.6 [gen7.xml](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-22.3.6/src/intel/genxml/gen7.xml#L548) 的第 63、126、128、548–592、1511–1530 行可核对枚举和位域。[isl.h](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-22.3.6/src/intel/isl/isl.h#L120) 第 120、160 行给出两种格式的编码 64、199。

## 0.2.0 新增的目标和视口状态

`j19_target_encode` 从同一 GGTT 账本中两个不同且固定的句柄取得可写渲染目标和只读状态页。它沿用单样本、非分块 B8G8R8A8_UNORM。共用的 `j19_target_color` 还可以编码 DirectDraw 使用的 B5G6R5_UNORM。两者均按 64 字节行距、偶数行占用、非空视口和授权长度检查。320 字节状态片段包括 RT0、像素着色器绑定表、SF/CLIP 与 CC 视口和裁剪矩形。另有 12 个命令字选择这些状态及绘图区。使用整数生成精确的半整数 IEEE-754 位模式。[渲染管线](../gen7pipe/) 和[命令生成器](../engine/) 在此基础上构造完整的离线批次。

参考 [VLV 2d 第 179 页](https://cdrdv2-public.intel.com/690878/intel-os-gfx-prm-vol2-cmd-ref-structures.pdf#page=179)、[第 221–222 页](https://cdrdv2-public.intel.com/690878/intel-os-gfx-prm-vol2-cmd-ref-structures.pdf#page=221)、[2b 第 19、44、136、171–172 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=19)及 [Mesa 22.3.6 的 Gen7 字段](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-22.3.6/src/intel/genxml/gen7.xml)。
