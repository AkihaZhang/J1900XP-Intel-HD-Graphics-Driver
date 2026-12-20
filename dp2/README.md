# DP2 三角形命令解码

本模块离线解码一小部分 `D3dDrawPrimitives2` 输入，输出三角形顶点与绘制时已知的状态。当前没有注册 Direct3D HAL，没有连接 Gen7，也不接触设备。宿主测试使用手工构造的字节流，尚未采集 XP 运行库的真实命令。

## 输入约定

`j19_dp2_decode` 接受两个独立的不可变字节区间，分别放命令和顶点。调用方事先处理各自的起始偏移，核实实际可读字节数并保证整个调用期间数据稳定。所有输入、输出和计数指针指向互不重叠的有效内存。不得直接传入用户指针、设备内存或回调结构。顶点区间长度以字节为单位，不能照抄未经换算的 DDI 顶点计数。

[命令头](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2command) 为 4 字节，依次为操作码、忽略的保留字节、非零 16 位计数。字段按小端读取，紧接载荷，不擅自补齐。操作码对照[微软 WDK 绑定](https://github.com/microsoft/windows-rs/blob/master/crates/libs/sys/src/Windows/Wdk/Graphics/Direct3D/mod.rs)。

| 操作码 | 支持的载荷与限制 |
|---|---|
| [8 · RENDERSTATE](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2renderstate) | 每条两个 DWORD。仅支持 ZENABLE 7（0–2）、CULLMODE 22（1–3）、LIGHTING 137（0 或 1） |
| [18 · TRIANGLELIST](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2trianglelist) | 整条命令只有一个 WORD 起始顶点索引。头部计数是三角形数，每个取连续 3 个顶点 |
| [25 · TEXTURESTAGESTATE](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2texturestagestate) | 每条 WORD 阶段、WORD 状态、DWORD 值。仅支持阶段 0 的 COLOROP=SELECTARG1 和 COLORARG1=DIFFUSE |
| [50 · SETSTREAMSOURCEUM](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2setstreamsourceum) | 单条，两个 DWORD。要求流号 0 且步长与 FVF 一致 |
| [52 · DRAWPRIMITIVE](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2drawprimitive) | 每条三个 DWORD，类型 4、起始顶点索引、非零三角形数。要求同一命令区间内先绑定流 0 |
| [59 · DRAWPRIMITIVE2](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2drawprimitive2) | 同上，第二个 DWORD 改为起始字节偏移，仅接受变换后的 XYZRHW |

顶点格式由调用方根据已知上下文指定。支持 XYZ + DIFFUSE（0x42，16 字节）或 XYZRHW + DIFFUSE（0x44，20 字节）。输出保留浮点数的原始位和 ARGB 色值，不校验坐标的几何意义。状态的 `known` 位只标记本区间内已收到的赋值。不会猜测初始状态，也不跨调用保持状态。

解析器先验证完整输入和输出容量，再写入按绘制顺序排列的三角形。容量单位为三角形。出现未知操作、格式、状态或边界错误会拒绝整个区间，返回错误类别、零个输出和出错命令在区间内的字节偏移。它不处理索引绘制、着色器、变换矩阵、纹理、渲染目标或清屏。完整的 D3D9 程序会产生超出这个子集的命令。

## 运行宿主测试

```sh
cc -std=c89 -pedantic -Wall -Wextra -Werror -O2 j19_dp2.c test_dp2.c -o test_dp2
./test_dp2
```

测试覆盖非对齐输入、截断头与载荷、多个状态及绘制记录、两种起始偏移、顶点越界、超大计数、输出容量和失败时保持输出不变。
