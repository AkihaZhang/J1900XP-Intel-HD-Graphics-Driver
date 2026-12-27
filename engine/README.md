# Valleyview 提交与完成

这里的渲染与复制命令由驱动生成。任何 DP2、用户缓冲或应用地址都不能作为命令环或批次传入。当前 XP 的显示设备尚未接入真实设备后端。测试中的命令环、读回与寄存器均由模型提供。

## 渲染批次

每份批次独占连续的三个 GGTT 页，依次存储状态和程序、命令、全零的预取后备页，外侧另留保护区。RCS 的 MI_BATCH_BUFFER_START 使用 GGTT，位 8 和位 11 均清零。状态基址的上界为第二页起点，按排他上界处理。发出前在 CPU 私有暂存区重新生成命令，和保存的副本逐字核对。此检查只能发现两份数据不一致，不能证明传入的映射合法。映射与权限另外由 [GGTT 模块](../gtt/) 核验。

| 顺序 | PIPE_CONTROL 目的 |
|---|---|
| 1、2 | 先等待写缓存刷出，再使只读缓存失效。随后选择 3D 管线并重发各类指针 |
| 3 | 在 MULTISAMPLE 前完成停顿与深度缓存刷新 |
| 4 | 在 PUSH_CONSTANT_ALLOC_PS 后、重配 URB 前等待命令流停稳 |
| 5–7 | 依次执行深度停顿、深度刷新、深度停顿，避免在一条命令里混用 |
| 8 | 执行渲染目标、深度与数据缓存写回，配合 TLB 失效和 GGTT 上的 64 位完成记录 |

[VLV 2b 第 116 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=116) 写明 PS 常量分配后要停顿。[Mesa 22.3.6 的 Crocus](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-22.3.6/src/gallium/drivers/crocus/crocus_state.c#L1343) 仅对 Ivy Bridge 采用这项措施。此处遵循公开的 Valleyview 手册，实际必要性和开销有待真机测量。

对渲染到纹理的连续作业采用 [VLV 第 7 卷第 23–24 页的第二种做法](https://cdrdv2-public.intel.com/690890/intel-os-gfx-prm-vol7-3d-media-gpgpu.pdf#page=24)。参考 [Linux i915 的 Gen7 同步实现](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/gen6_engine_cs.c#L289)以及 [VLV 2b 第 450–451、532–537、559–563 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=450)。

## 串行调度

BCS 以 MI_FLUSH_DW 收尾。两个引擎使用不同的完成缓存行。调度器只在两次读取的代次和序号稳定、HEAD 追上已发布的 TAIL 后推进。异常或超时会阻止继续提交。传输层在写 TAIL 前复查环配置、授权和进度。它不能替代平台初始化、Forcewake、真实的内存屏障或 DMA 停止证明。硬件状态页寄存器仍需用设备资料和只读观测交叉核对。

在根目录运行 `python verify.py`。将 `J19_GENXML` 指向 Mesa 22.3.6 的 `src/intel/genxml/gen7.xml` 可额外验证命令次序及字段。所有这些验证都在离线环境完成。

## 映射后端

[j19_window.c](j19_window.c) 把提交端口和 GGTT 驻留管理器接到同一份平台授权及[私有 DMA 池](../gtt/README.md)。以下条件仍需由平台实际提供。当前安装驱动没有提供这些条件，也未在真实 BAR 上运行该后端。

1. 必须是已确认写保护有效的 Valleyview B0 或更新步进。平台独占 GGTT 区段，预先用同一保护页填入空闲区，持有 Forcewake，提供完整、不可缓存的 4 MiB BAR0 及独立的设备可见内存映射。当前 GDI 微型端口的 2 MiB 映射无法通过检查。
2. 表项只允许在独占区间内、登记的驻留范围内写入，值只允许本分配的翻译或保护页。内存屏障、GT 空闲和 DMA 已停止的证明由平台回调提供。寄存器确认读回不能代替 CPU 屏障。
3. 外部所有者负责引擎、上下文、状态页和空环初始化。后端只读环配置，拒绝不符合约定的初始值。对引擎只写 RCS 或 BCS 的 TAIL，禁止自行尝试其他状态页寄存器。GGTT 更新单独允许写入 GFX_FLSH_CNTL 的失效位。
4. 每个渲染批次在 CPU 私有暂存区重建，核对目标、纹理和深度分配，再写入三页专用内存并逐字读回。发布前再次确认对应代次的资源仍驻留。复制引擎的命令从已授权表面范围重建并核对。所有输入均为内核构造的类型化作业。
5. 失去授权、发布不确定或读回异常时停止接收新作业。由平台确认两台引擎停止后才能撤销翻译。退还给平台时，保护页仍需保留至最后一条引用它的 PTE 都已替换。

[映射测试](test_window.c)使用内存数组替代 BAR 和 DMA，在 3072 次提交中交错填充、纹理或深度操作和色键复制。测试还会注入过时的资源代次、错误寄存器、被改动的批次、外部翻译和失败的停机。仅验证软件逻辑，无法测量实际缓存可见性、时序或复位效果。
