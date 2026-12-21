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
