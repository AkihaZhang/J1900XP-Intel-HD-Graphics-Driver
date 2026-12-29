# XP DP2 绘制与清除命令解码

本模块离线解码部分 [D3dDrawPrimitives2 命令](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ne-d3dhal-_d3dhal_dp2operation)，保留绘制顺序、索引展开后的顶点、状态和清除矩形。输入为按 DDI 格式手工构造的字节流。尚未采集 XP 真机命令，也没有注册 HAL、访问设备或提交 GPU 工作。

## 使用方法

每个独立上下文调用一次 `j19_dp2_init(&ctx, width, height)`，指定已核实的目标宽高，均须在 1 至 2147483647 之间。初始视口覆盖整个目标，渲染状态未知，流尚未绑定。以下例子假设顶点格式为 XYZ 加漫反射颜色。

```c
j19_dp2_context ctx;
j19_dp2_event events[8];
j19_u32 written, offset;
int rc = j19_dp2_init(&ctx, 640, 480);
if (rc == J19_DP2_OK) {
    rc = j19_dp2_decode_events(&ctx, commands, command_bytes,
                               vertices, vertex_bytes, J19_XYZ_DIFFUSE,
                               events, 8, &written, &offset);
}
```

- 成功后按顺序读取前 `written` 个事件。原样保留 `ctx` 供下一次调用，纯状态命令也会提交状态。流绑定只记录步长，不保留顶点指针。每次调用都要提供当前绘制所需的顶点快照。
- `J19_DP2_DRAW` 的 `data.draw.triangle` 与原接口格式相同。`data.draw.vertex_offsets[3]` 是三个源顶点的字节偏移，`edge_flags` 保留线框边标志，`viewport` 为绘制时视口。`triangle.state.known` 和 `extra.known` 分别标记基础与扩展状态中已明确设置的字段。
- `J19_DP2_CLEAR` 的 `data.clear.argb` 为输入色值，`data.clear.rect` 为左上含、右下不含的非空矩形。每个有效矩形消耗一条事件容量。此处只解码，实际执行还需要根据目标像素格式转换颜色。
- 原 `j19_dp2_decode` 仍逐次独立解码，容量单位为三角形。它新增对 3 和 26 两种索引列表的支持，`vertex_offset` 记录首个顶点的字节偏移。旧结构只提供展开后的顶点，不保留边标志。遇到新增状态、视口或清除会拒绝整个区间，避免悄悄丢失事件。

调用方事先处理命令与顶点的起始偏移，核实可读字节数。输入、上下文、输出和计数指针必须指向有效且互不重叠的内存。输入须为调用期间不可变的私有快照，不能直接使用用户指针、设备地址或回调结构。每个上下文须串行调用。

解析器先在局部副本中检查完整输入与输出容量，成功后才写入结果并更新上下文。输入被拒绝时，原上下文和事件数组不变，`written` 为零，`offset` 为出错命令头在本次输入中的字节位置。成功时 `offset` 等于命令总字节数。容量为零时可传空输出指针，仅在没有输出事件时成功。

## 命令范围

[命令头](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2command) 由操作码、忽略的保留字节和 16 位计数组成。字段按小端读取，紧接载荷，不补齐。除 42 指定情形外，本子集要求非零计数。数值对照[微软 WDK 绑定](https://github.com/microsoft/windows-rs/blob/master/crates/libs/sys/src/Windows/Wdk/Graphics/Direct3D/mod.rs)。

| 操作码 | 支持的载荷与限制 |
|---|---|
| [3 · INDEXEDTRIANGLELIST](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2indexedtrianglelist) | 每个三角形三个 WORD 顶点索引和一个 WORD 边标志。只接受 0x100、0x200、0x400 的组合或零 |
| [8 · RENDERSTATE](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2renderstate) | 每条两个 DWORD。基础状态为 ZENABLE 7（0–2）、CULLMODE 22（1–3）、LIGHTING 137（0 或 1） |
| [18 · TRIANGLELIST](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2trianglelist) | 一个 WORD 起始顶点索引，头部计数为三角形数，每个取连续 3 个顶点 |
| [25 · TEXTURESTAGESTATE](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2texturestagestate) | WORD 阶段、WORD 状态、DWORD 值。阶段 0 支持漫反射、单纹理选择、调制、加法与减法，详见[渲染管线](../gen7pipe/README.md) |
| [26 · INDEXEDTRIANGLELIST2](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2indexedtrianglelist2) | 整条命令先给一个 WORD 基准索引，再给每个三角形三个 WORD 相对索引。按 32 位相加后逐个检查边界，三条边均可见 |
| [28 · VIEWPORTINFO](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2viewportinfo) | 单条，四个 DWORD 为 X、Y、宽、高。拒绝空视口和超出目标的视口 |
| [42 · CLEAR](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2clear) | 标志、颜色、深度位、模板值共 16 字节，紧接计数个 16 字节有符号 RECT。支持颜色、D16 或两者同时清除，未实现模板 |
| [50 · SETSTREAMSOURCEUM](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2setstreamsourceum) | 单条，两个 DWORD。要求流号 0 且步长与 FVF 一致 |
| [52 · DRAWPRIMITIVE](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2drawprimitive) | 每条三个 DWORD，类型 4、起始顶点索引、非零三角形数。要求先绑定步长匹配的流 0 |
| [59 · DRAWPRIMITIVE2](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2drawprimitive2) | 同上，第二个 DWORD 改为起始字节偏移，只接受变换后的 XYZRHW |

扩展接口还解析以下[渲染状态](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3drenderstatetype)。FILLMODE 8 接受 1–3，SHADEMODE 9 接受 1–2，ZWRITEENABLE 14 与 ALPHABLENDENABLE 27 接受 0 或 1，ZFUNC 23 接受 1–8，COLORWRITEENABLE 168 接受 0–15。

CLEAR 的 TARGET（1）要求至少一个完全在目标内的矩形，不再次裁剪。TARGET 加 COMPUTERECTS（9）会按视口求交，跳过空交集。此标志组合允许计数为零，表示整个当前视口。原始空矩形、反向矩形和模板清除均拒绝。D16 清除要求存在匹配的深度绑定，见[深度缓冲说明](../gen7pipe/README.md)。

基础三角形接口支持 XYZ + DIFFUSE（0x42，16 字节）或 XYZRHW + DIFFUSE（0x44，20 字节）。事件接口还支持各带一组二维纹理坐标（0x142 和 0x144，24 和 28 字节）。这四种布局在事件接口中也都可以省略漫反射字段（0x002、0x004、0x102、0x104）。包括纯状态调用也请传入有效格式。坐标保留浮点位模式。屏幕坐标的范围由[顶点编码器](../gen7draw/README.md)复核。带资源的事件接口处理流和索引缓冲绑定、目标切换、固定功能矩阵及第一纹理阶段。支持下述受限的顶点与像素着色器。

## 宿主测试

```sh
cc -std=c11 -pedantic -Wall -Wextra -Werror -O2 j19_dp2.c j19_ps.c j19_vs.c test_dp2.c -o test_dp2
./test_dp2
```

测试覆盖两种索引布局、跨 65535 的基准索引、截断、边标志、跨调用状态、视口裁剪、容量和失败回滚。另对含状态、清除和多种绘制命令的样本逐位翻转，检查成功输出的边界或失败后的完整性。可以加 `-fsanitize=address,undefined` 运行内存和未定义行为检查。

## Alpha 测试与裁剪

扩展接口保留渲染状态 15、24、25、174 和 SETSCISSORRECT（79）。Alpha 参考值是 0–255 的整数。八种比较函数映射至 Gen7 BLEND_STATE，启用时同时设置 WM 的 Pixel Shader Kills Pixel 和 COLOR_CALC_STATE 的 UNORM8 参考值。相应像素程序均输出浮点 Alpha。关闭测试时硬件比较函数复位为 ALWAYS。

裁剪矩形可大于视口，必须位于目标内。绘制只改变覆盖范围，保留视口变换。切换目标会把裁剪矩形恢复到整个新目标。清除操作遵守 COMPUTERECTS 与裁剪开关。空交集跳过清除，绘制用 Xmin 大于 Xmax 的空矩形。

字段取自微软 [D3D9 渲染状态](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3drenderstatetype)、[裁剪规则](https://learn.microsoft.com/en-us/windows/win32/direct3d9/scissor-test)、[DP2CLEAR](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2clear)，以及 Intel [VLV 2d 第 26、50 页](https://cdrdv2-public.intel.com/690878/intel-os-gfx-prm-vol2-cmd-ref-structures.pdf#page=26)、[2b 第 180 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=180)与[第 7 卷第 408 页](https://cdrdv2-public.intel.com/690890/intel-os-gfx-prm-vol7-3d-media-gpgpu.pdf#page=408)。

## 多三角形绘制

`j19_dp2_decode_groups` 在验证与回放两遍中以相同规则把一条 DP2 命令分成多组。每组保留第一个事件的完整状态，其余三角形只保留顶点和 UV。命令之间、清屏前后不合并。每个条带重新确定奇偶绕序，每个扇形重新选中心。超过容量时回退整个事务。

每次调用最多使用 16 组。一组三角形可用状态页后半段的 2048 字节。以下为单条绘制命令且无其他作业时的容量上限。

| 布局 | 每组三角形 | 每次调用的三角形 |
|---|---:|---:|
| XYZ + DIFFUSE | 42 | 672 |
| XYZRHW + DIFFUSE | 34 | 544 |
| XYZ + DIFFUSE + TEX1 | 28 | 448 |
| XYZRHW + DIFFUSE + TEX1 | 24 | 384 |

每组生成一条顺序 TRILIST。程序只打包和提交驱动创建的副本，用户缓冲释放后仍可独立核对。没有测量实际帧率。

## Direct3D 9 表面操作

[DP2COLORFILL](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2colorfill) 的操作码为 82，每条记录 24 字节。独立的目标句柄和矩形用于填充 32 位颜色表面，保留当前视口、裁剪、深度、纹理和渲染目标绑定。

[DP2BLT](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2blt) 的操作码为 81，每条 52 字节。只接受不同的同格式表面、零级 MIP 和完整落在各自表面内的非空矩形。相同尺寸走 BCS。尺寸不同时，过滤值 0 和 1 采用点采样，2 使用线性过滤。由于采样器钳位于整张纹理边缘，线性缩放目前只接受完整源图，避免混入矩形以外的纹素。缩放限制与 [DirectDraw 路径](../hal/README.md)一致。

图像、可绑定渲染目标、深度表面和缓冲句柄分开验证。每个操作数需要属于同一个 DirectDraw 客户端与进程。所有用到的表面持有到最后一次完成。两个命令都不接收任意地址。系统内存使用下面的专用路径。

[测试](../tests/test_transfer.py)将两次填充、纹理缩放、等尺寸复制、清屏与三角形绘制排在同一次调用中，交叉检查提交次序、表面地址和完成条件。宿主 C 测试逐字节截断多记录输入，检查错误位置、容量和失败回退。

## 从系统内存上传

- [DP2SURFACEBLT](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2surfaceblt) 为 96，每条 52 字节。从系统内存向显存上传相同格式、相同尺寸的矩形。两端 MIP 层和保留标志均须为零。对应 [UpdateSurface 的限制](https://learn.microsoft.com/en-us/windows/win32/api/d3d9/nf-d3d9-idirect3ddevice9-updatesurface)。
- [DP2TEXBLT](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2texblt) 为 38，每条 36 字节。由目标点和源矩形计算复制范围。支持单层二维纹理从系统内存上传或在显存内复制，尚不支持托管预加载、立方体和多级复制。
- [D3dCreateSurfaceEx](https://learn.microsoft.com/en-us/windows/win32/api/ddrawint/nc-ddrawint-pdd_createsurfaceex) 建立同一进程、局部 DirectDraw 对象与句柄的关联。系统内存表面以空 fpVidMem 通知释放，也可随局部对象一起解除。当前仅接受严格匹配的 X8R8G8B8、A8R8G8B8 正行距表面。
- 平台需验证源仍然有效，按矩形捕获私有副本。驱动在提交前把有效像素逐行复制到只读 DMA 分配，按 64 字节对齐，填充为零。BCS 只读取这些页。缺少捕获服务时不接受系统表面。最后一条作业完成或安全停止以前不会释放上传页。

[上传测试](../tests/test_upload.py)使用独立 x86 夹具检查完整上传数据、源与目标页权限、BCS 到 RCS 的顺序、源指针修改、句柄重用、内存不足和停机重试。系统捕获与完成事件均由模拟平台提供。具体 XP 运行库如何选择上传命令仍待确认。

## D3D9 顶点声明

[创建声明](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2createvertexshaderdecl)时解析 71 后按数量给出的八字节元素。只接受第零条流、默认方法和用法索引零。元素逐项匹配[微软的 FVF 映射](https://learn.microsoft.com/en-us/windows/win32/direct3d9/mapping-fvf-codes-to-a-directx-9-declaration)。允许计数内包含末尾的 D3DDECL_END，绝不扫描到本条记录以外寻找它。

- 每个上下文保存最多 16 个独立声明。奇数句柄属于运行库，偶数为 FVF。[绑定声明 73](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2vertexshader) 支持这两种形式。删除 72 会使使用中的声明失效，必须显式重绑。已生成的三角形保有自己的格式和顶点快照。
- 76 的零句柄表示使用固定功能顶点处理。95 只支持第零条流正常逐顶点步进。尚未处理实例化、多个流或通用着色器字节码。
- [x86 测试](../tests/test_decl.py)核对四种布局的声明与旧格式入口生成相同状态和命令。覆盖上下文隔离、容量、句柄重用、错误偏移和提交前失败回滚。

## 不含颜色的顶点

固定功能无光照绘制允许输入只含位置或位置和纹理坐标，按照[微软的漫反射缺省值](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dta)补入不透明白色。源步长只用于输入边界和寻址，不能据此推断字段。比如 20 字节可表示 XYZ 加 TEX1，也可表示 XYZRHW 加颜色。流、声明与 FVF 必须一致。补色后的私有顶点采用上表格式，组容量也以补色后为准。

[模拟 x86 测试](../tests/test_layout.py)分别用普通流和带偏移的索引缓冲绘制跨组几何。逐字节对照省略颜色与显式白色两种输入的状态页和批次。宿主分组测试对八种输入布局共检查 8192 个事务。

## D3D9 像素着色器

按 [D3DHAL_DP2CREATEPIXELSHADER](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2createpixelshader) 和 [D3DHAL_DP2PIXELSHADER](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2pixelshader) 解码。XP 运行库提供的句柄仅在当前上下文有效。

- 54 根据字节长度读取一段最多 4096 字节的 ps_2_0 程序，只创建，不切换。每个上下文最多八个程序。
- 56 使用非零句柄切换程序。零恢复固定功能，保留先前纹理阶段状态。55 删除已解除绑定的程序。当前拒绝直接删除绑定中的程序。
- [解析器](j19_ps.c)检查版本、[指令长度和控制字段](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/instruction-token)、注释长度、寄存器类型、写掩码、读取前定义和唯一的末尾 END。保留已校验的向量操作，每次绘制携带自己的副本。
- 可用 v0 漫反射输入和单次 [texld r0, t0, s0](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/texld---ps-2-0)。无采样程序目前要求顶点布局不带纹理坐标。支持 r0 到 r11，每个程序的常量装载与算术指令合计最多九条，包括最后的 [mov oC0](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx9-graphics-reference-asm-ps-registers-output-color)。可选饱和运算，暂不支持分支和通用顶点程序。
- 支持三源 [mad](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/mad---ps) 和 [lrp](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/lrp---ps)。三个源可以单独选择分量和取负，允许三个不同的临时向量。按照 [ps_2_0 寄存器读端口](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx9-graphics-reference-asm-ps-registers-ps-2-0)约束，同一条指令最多读取同一常量两次。
- 支持 [dp3](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dp3---ps) 和 [dp4](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dp4---ps)。分别对重排后的前三个或全部四个分量做点积，再写到指定分量。点积即便只写入 Alpha，也需要验证所有参与点积的源分量。
- 临时向量支持 15 种非空[目的写掩码](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx9-graphics-reference-asm-ps-registers-modifiers-write-mask)。例如先写入 r1.rgb，再设置 r1.a，可以组合出完整的 r1。每次只检查本次输出会读取的源分量，重排引用的分量必须已有值。读取未初始化通道会拒绝整个批次。
- 算术源支持 [ps_2_0 分量选择](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx9-graphics-reference-asm-ps-registers-modifiers-source-register-swizzling)的 xyzw、xxxx、yyyy、zzzz、wwww、yzxw、zxyw 和 wzyx，可分别[取负](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx9-graphics-reference-asm-ps-registers-modifiers-source)。拒绝其他重排、相对寻址和未实现的修饰符。texld 仍使用固定参数，最终 mov oC0 要求完整、未经修饰的源。

[宿主解析测试](test_ps.c)检查非对齐输入、逐字节截断、1056 次单比特变化、句柄与回滚。[x86 联调](../tests/test_shader.py)同时检查固定功能切换、寄存器值和错误路径。详见 [EU 编码](../gen7pipe/README.md)。

### 像素程序常量

[DP2 57](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2setpixelshaderconst) 支持连续更新 c0 到 c31。每个寄存器是四个单精度数，按上下文保存。程序还可以携带一条 [def](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/def---ps) 定义，覆盖该程序对指定常量的读取，保留应用程序设置的数值供后续切换使用。单条算术指令只能读取一个不同的常量寄存器。

驱动仅快照程序引用的向量，每个程序最多引用四个不同的常量向量，按引用序号升序紧凑装入 g64 到 g79。每个向量的四条立即数广播算作一个向量操作。数值按原始位模式传递，拒绝无穷和 NaN，不在内核使用浮点运算。[x86 测试](../tests/test_const.py)检查单次调用中连续更新和切换程序的结果，以及更新失败时的回滚。

内核使用 `j19_dp2_plan`。原上下文和下一状态指针必须不同，每个适配器只用一个串行工作区。出错后工作区内容无效，保持原状态。静态栈检查与回放详见[内核检查说明](../compat/README.md)。

## D3D9 顶点程序

[DP2 74](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2createvertexshaderfunc) 创建独立的 vs_2_0 函数。每个上下文有八个槽位，单个程序最多 4096 字节。75 删除已解绑的程序，76 切换函数或用零恢复固定功能。顶点声明、顶点函数和像素程序可使用相同数值的句柄。[DP2 48](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2setvertexshaderconst) 逐段设置 [c0 到 c255](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx9-graphics-reference-asm-vs-registers-vs-2-0)，与像素常量独立。

[解析器](j19_vs.c)接受 v0 位置、v1 颜色和可选 v2 纹理坐标。必须显式选用匹配的 XYZ 布局。位置可直接写入 oPos，也可用一条 [m4x4](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/m4x4---vs) 或四条独立 dp4 指令生成。颜色直接写入 oD0，纹理坐标直接写入 oT0。未实现任意寄存器映射、光照、变形、骨骼蒙皮或流程控制。

[x86 测试](../tests/test_vs.py)用非对称矩阵验证行序、透视 W、常量边界、两条 SIMD4 顶点、函数切换、句柄重用和与像素程序同时启用。宿主测试覆盖全部 256 个 m4x4 起始寄存器、逐位修改和非对齐输入。

## 事件查询命令

在具有写回服务的私有 HAL 上下文中，`j19_dp2_plan` 支持 CREATEQUERY（84）、DELETEQUERY（90）和 ISSUEQUERY（91）。仅处理 EVENT 类型。标记计数对应已经生成的作业组，不能从三角形数量、命令字节数或用户提交的 ID 推导硬件完成状态。新的标记在私有临时区中等待 [HAL](../hal/README.md#direct3d-9-事件查询) 绑定。应用提交的 RESPONSEQUERY、RESPONSECONTINUE、BEGIN 和其他查询类型均不被接受。单独的查询流或空轮询无需顶点输入。
