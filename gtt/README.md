# Valleyview GGTT 区间分配与映射计划

本模块在普通内存里管理一段明确授予的 GPU 地址空间，编码和校验 4 KiB 全局页表项。它不读取现有页表、不锁定 Windows 内存、不写设备、不执行命令。成功返回代表离线账目及数值范围满足约束，不能证明物理页归属、驻留情况或 GPU 实际映射。

## 使用约定

1. 调用者负责串行化所有访问。每个地址空间维护一个私有的 `j19_gtt_arena`。初始化时传入非零、全局唯一且不复用的 epoch 和页对齐的区间起点、长度。上限为 2 GiB，实际授予范围由平台决定。不可用 BAR 大小推算空闲显存。不要复制或重新初始化仍在使用的 arena。
2. 在分配前用 `j19_gtt_reserve` 按绝对 GPU 地址预留固件、显示扫描、页表等占用区间。预留持续到 arena 退役。如果无法核实空闲范围，则不得授权。预留和分配共用 64 个槽。
3. `j19_gtt_alloc` 按最低可用地址分配，允许非整页请求。对齐值以字节计，须为至少 4096 的二次幂。分配前后各留一个独占的 4 KiB 保护区，不与其他分配共用。保护区只从分配账目中排除，硬件页表未被修改，不会自动触发访问异常。
4. `j19_gtt_bind` 接受由可信内存管理器单独授权的连续 DMA 页，参数单位是页帧号和页数。页数必须精确覆盖向上取整后的全部分配。本版要求非零页帧、物理范围低于 4 GiB，拒绝当前 arena 中与既有绑定重叠的页。跨 arena 冲突、DMA 可见性、页锁定、内存清零及其他系统用户的所有权由上层处理。禁止直接传入应用指定的页号、地址或权限。
5. 绑定后才可 `j19_gtt_pin`。持有 pin 才可调用只读的 `j19_gtt_describe` 和 `j19_gtt_plan`。前者返回 GPU 基址、映射字节数、授权区间的排他上界、原始请求大小及可写标志。提交验证必须使用 `requested_bytes` 限制有效载荷，避免访问页尾填充，并在每个写目标检查 `writable`。后者按分配内的相对页号生成一段连续计划，每项为绝对 GGTT 索引和 PTE 数值，不包含保护区。输出须独立、可写、对齐且容量真实。任何错误都不会改写输出。
6. 每个使用者应持有自身引用，新分配自带一个引用。共享时用 `retain` 和 `release` 配对。所有消费者完成前必须保持固定，最后依次 `unpin`、`unbind`、`release`。有固定时拒绝解绑，仍绑定时拒绝释放最后一个引用。计数器溢出被拒绝。句柄由 epoch、槽号、代数组成，复用槽位会改变代数，代数耗尽后永久停用该槽。句柄不能作为用户态安全凭证。

以下离线示例中，申请 4097 字节会映射两页。第一个保护页占用 GPU 区间起点，负载从 `0x101000` 开始。十六进制数字均为测试数据。

```c
static j19_gtt_arena a;
j19_gtt_handle h;
j19_gtt_region r;
j19_gtt_entry plan[2];
/* 单次测试示例，任何失败都终止整个离线用例。 */
if (j19_gtt_init(&a, 1, 0x100000, 0x1000000) ||
    j19_gtt_alloc(&a, 4097, 4096, &h) ||
    j19_gtt_bind(&a, h, 0x2000, 2, 0) ||
    j19_gtt_pin(&a, h) ||
    j19_gtt_describe(&a, h, &r) ||
    j19_gtt_plan(&a, h, 0, 2, plan, 2)) return 1;
/* plan[0] = {0x101, 0x02000001}, plan[1] = {0x102, 0x02001001} */
if (j19_gtt_unpin(&a, h) || j19_gtt_unbind(&a, h) ||
    j19_gtt_release(&a, h)) return 1;
```

## Valleyview 页表格式

Intel [Valleyview PRM 第 5 卷，第 20–22 页](https://cdrdv2-public.intel.com/690888/intel-os-gfx-prm-vol5-memory-views.pdf#page=21) 给出全局 GTT 格式及步进差异。[第 27–28 页](https://cdrdv2-public.intel.com/690888/intel-os-gfx-prm-vol5-memory-views.pdf#page=27) 说明 GGTT 的单级索引与容量限制。采用专门列出的 VLV 全局页表定义。

| PTE 位 | 编码 |
|---|---|
| 31–12 | 物理地址 31–12 位 |
| 11–4 | 物理地址 39–32 位。受限计划只使用 32 位 DMA 地址，此处为零 |
| 3 | GFDT。计划默认清零 |
| 2 | 本模块按手册保留，始终为零。i915 对 BYT 使用侦听位的差异见[技术对照](../docs/IVB-VLV.md)，本解码器不能用于解析任意在用页表 |
| 1 | GT 写权限。仅 B-0 及以后步进生效，CPU 经显存窗口写入不受此位约束 |
| 0 | 有效位。独立编解码器仅接受有效项 |

独立编解码器覆盖该格式的 28 位页帧号。字段宽度不代表机器可寻址的物理内存大小。Intel 建议未使用的 GGTT 页也映射到占位页，不能直接把保护区理解为硬件无效项。实际驱动仍需验证平台、保护所有非授权页、正确处理缓存与 TLB、遵守在途 GPU 工作的完成顺序，并做好复位恢复。

## 测试

宿主机运行独立位图模型与区间分配器的 5000 轮对照，还覆盖 16384 组 PTE 往返、固定与引用计数、过期句柄、计数饱和、首尾保护区、物理别名、越界、输出哨兵和页表分段计划。

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror j19_gtt.c test_gtt.c -o test_gtt
./test_gtt
```

LLVM-MinGW 可以将相同测试编成无 CRT 的 i686 模拟器输入。测试映像没有 Windows 驱动入口，不能安装或作为应用启动。用 x86 模拟器加载映像到首选基址并调用入口，EAX 返回 0 表示成功，其他值表示失败的源代码行号。

```sh
i686-w64-mingw32-clang -std=c11 -O2 -march=i686 -ffreestanding -fno-stack-protector -mno-sse -mno-sse2 -Wall -Wextra -Werror -DJ19_GTT_EMU -c j19_gtt.c test_gtt.c
llvm-nm --undefined-only j19_gtt.o
lld-link /dll /subsystem:native,5.01 /machine:x86 /nodefaultlib /entry:gtt_test@0 /base:0x180000 /out:test_gtt.pe test_gtt.o j19_gtt.o
```

## 页表安装、核对和撤销

`j19_resident.c` 消费分配器的计划，按设备私有接口请求读写。调用者必须先证明设备空闲、显存页和整段 GPU 地址独占、写保护有效、缓存策略与页表一致，并且持有电源和设备访问权。仅有 PCI ID、BAR 长度或空白页表项都不满足要求。当前只有 [模拟设备](../tests/model_pt.h) 提供该接口，微型端口没有扩大映射或启用实际写入。

- 平台必须提供一张固定的只读占位页，所有未用项和每段两端的保护页都要指向它。当前仅接受低于 4 GiB、物理连续、无 GFDT、位 2 清零的计划。确认实际芯片步进支持写保护后才可考虑使用。
- 安装先逐项检查，记录可能受影响的完整范围并额外固定，再写入、发布、请求失效、读回和核对。普通撤销在确认设备空闲后恢复占位项并核对。覆盖意外条目、收编固件分配和主动尝试未知寄存器都不属于该接口。
- 失败的写入也可能已生效。此时停止提交，保留内存直到独占条件恢复。清理先核对所有范围，遇到外来映射便停止。只有全部恢复并读回后才释放额外固定。占位页的基础固定由平台继续持有。
- HAL 在提交前还核对收据、命令环、硬件状态、表面及批次的在用映射。VB 和 IB 经 CPU 快照进入批次，原始缓冲无需安装到 GGTT。

地址和顺序参考 [Linux i915 Gen6/7 GGTT 映射窗口](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ggtt.c#L879-L915)、[失效和回读](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ggtt.c#L183-L190)、[寄存器定义](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt_regs.h#L1516-L1517)及上面的 Intel 手册。当前按 BAR0 偏移 0x200000 的 GTTADR 和 0x101008 的 GFX_FLSH_CNTL 编码。失效寄存器回读只用于确认写入顺序，渲染是否完成另查独立收据。

`gtt/test_resident.c` 对安装、单项校验、整表校验、撤销和清理注入 178 次故障。另有 `tests/test_resident.py` 通过 x86 回调检查异常页表项、不可发布的对象和停机重试。

## 私有 DMA 内存池

[j19_pool.c](j19_pool.c) 在平台已经独占的一段连续设备地址及一份对应的不可缓存 CPU 映射上做子分配。设备地址和 GGTT 图形地址分别分配。调用者提供的授权必须覆盖整个范围，属于同一代设备，地址按页对齐且位于 4 GiB 以下。CPU 映射只供内核使用，任何进程都不能直接映射此池。管理器不会从 PCI BAR、空 PTE 或应用指针推断可用页面。

- 只读角色有保护页、命令环、批次和上传源。允许 GT 写入的角色有硬件状态页、完成记录、颜色和深度表面。每次查找都核对类型、代次、请求字节数、写权限和首个翻译条目。
- 申请与释放时都清空整个页，包括请求末尾的填充。释放要求调用者已经证明 GPU 停止使用该分配，且只剩分配者的一个引用和一个固定计数。GGTT 驻留持有第二个固定计数，阻止过早清空。清空与设备访问之间还需要平台屏障。
- 接口只接收已验证的分配。XP 微型端口尚未提供这份授权。微软的 [VideoPortAllocateCommonBuffer](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/video/nf-video-videoportallocatecommonbuffer) 返回设备逻辑地址与 CPU 地址。[AllocateCommonBuffer 说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nc-wdm-pallocate_common_buffer)指出，x86 平台上仅凭 CacheEnabled 参数不能保证得到不可缓存的内存。这里不把该参数当作缓存一致性证据，也未引入新版 DMA API。

[宿主测试](test_pool.c)用独立的位图检查首次适配分配、回收、空间不足、失效句柄、保护区、页尾清零和驻留期。缓存属性、DMA 可达性与真实授权仍需平台验证。
