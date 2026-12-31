# Valleyview 真实后端的硬件状态页与初始上下文证据核对

本文记录 J1900XP 离线私有后端接管真实 Valleyview（`8086:0F31`）前，关于 **HWSP（硬件状态页）寄存器、初始上下文（dummy workload）、电源与 forcewake 前提** 的一手资料交叉核对结果。纯资料审查，未访问真机、未修改驱动代码、未给出寄存器写入顺序。

资料基线：
- **Intel Valleyview PRM Vol 2c**（`IHD-OS-VLV-Vol2pt3-04.14`，[PDF](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf)）
- **Linux v6.6 `drivers/gpu/drm/i915`**（固定标签 `v6.6`）
- 与现有 [Ivy Bridge 复用评估](IVB-VLV.md) 互补，不重复其二进制对照。

## 1. 现有代码假设起点

- [engine/j19_port.c](../engine/j19_port.c)：仅允许写入 RCS（`0x2030`）/ BCS（`0x22030`）的 `TAIL`。只读校验 `RING_CTL`、`RING_START`、`RING_TAIL`、`RING_HEAD` 及 HWSP 寄存器 `0x4080`（RCS）、`0x4280`（BCS），明确拒绝写或试探 `0x22080`。要求两块独立 4 KiB `hwsp[2]` 且不得与 `receipts` 页重叠。
- [engine/j19_window.c](../engine/j19_window.c)：`addressing()` 只读核对 `0x229c`/`0x2229c`（拒绝 PPGTT）、`0x209c`/`0x2209c`（拒绝停止的解析器与不符同步位）、`0x20c0`/`0x220c0`（拒绝未结束 SyncFlush）；`read_engine()` 白名单仅包含 `0x4080`、`0x4280` 及两套环四寄存器。
- [engine/j19_gt.c](../engine/j19_gt.c)：实现 VLV 双域 forcewake 握手（Render `0x1300b0`/`0x1300b4`、Media `0x1300b8`/`0x1300bc`）和共享 FIFO 余量检查，不接管平台电源、PCBR 或初始上下文。
- [hal/j19_owner.h](../hal/j19_owner.h)：通过 `j19_layout` 将 `epoch`、`ring[2]`、`hwsp[2]` 的可信初始化责任完全交给外部平台所有者。

## 2. RCS / BCS 的 `0x4080`、`0x4280`、`0x22080` 逐项核对与冲突

| 偏移 | PRM Vol 2c 命名与用途 | Linux `v6.6` 源码定义与调用点 | 当前结论 / 冲突 |
|---|---|---|---|
| `0x04080` | [p.130](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=130) `GAM_HWSP_REG`：RCS 4 KiB 对齐 GGTT 地址；[p.160](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=160) `HWS_PGA` 同时列出 `04080h` = `RCS_HWS_PGA` | [`intel_gt_regs.h:298`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt_regs.h#L298) 定义 `RENDER_HWS_PGA_GEN7` = `0x4080`；[`intel_ring_submission.c:84-95`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L84-L95) 在 `GRAPHICS_VER == 7` 下对 `RCS0` 写入该地址 | **各方一致**（PRM 两处与 i915 均指向 `0x4080`）；但注意下述 forcewake 范围差异 |
| `0x04280` | [p.108](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=108) `GAB_HWSP_REG`：Blitter 仲裁器（GAB）使用的 4 KiB 对齐 GGTT 地址，注明通过 Global GTT 翻译并由 PTE 决定 snoop 属性（另见 [p.107](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=107) `GAB_ERR_REPORT` `24094h` bit 7：HWSP GGTT fetch 异常） | [`intel_gt_regs.h:347`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt_regs.h#L347) 定义 `BLT_HWS_PGA_GEN7` = `0x4280`；[`intel_ring_submission.c:96-98`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L96-L98) 在 `GRAPHICS_VER == 7` 下对 `BCS0` 写入该地址（`set_hwsp` -> `ring_setup_status_page` [`L137-L143`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L137-L143) <- `xcs_resume` [`L192-L210`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L192-L210)） | **i915 与 PRM p.108 一致**，项目当前 `j19_port.c` 也只读核对 `0x4280` |
| `0x22080` | [p.160](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=160) `HWS_PGA`（Source: BSpec）列出 `22080h` = `BCS_HWS_PGA`（以及 `12080h` = `VCS_HWS_PGA`），注明写该寄存器后须向 **Render** command streamer 派发负载 | Linux `v6.6` `gt/intel_engine_regs.h:66` 定义 `RING_HWS_PGA(base) = base + 0x80`（[`L66`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_engine_regs.h#L66)）与 `BLT_RING_BASE = 0x22000`（[`i915_reg.h:918`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/i915_reg.h#L918)），但在 [`intel_ring_submission.c:84-110`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L84-L110) 中仅 `GRAPHICS_VER < 6` 才走 `RING_HWS_PGA(engine->mmio_base)`，`GRAPHICS_VER == 6` 走 `RING_HWS_PGA_GEN6(base)`（[`intel_engine_regs.h:247`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_engine_regs.h#L247)），`GRAPHICS_VER == 7`（含 VLV）完全不访问 `0x22080` | **未决冲突**：PRM p.160 把 `22080h` 标作 `BCS_HWS_PGA`，但 PRM p.108 与 Linux v6.6 `set_hwsp()` 在 Gen7 上使用 `0x4280`。现有资料无法判定 `0x22080` 在真实 0F31 硅片上是否是别名、镜像、历史遗留或无效槽位，**保留冲突，不臆测也不写入** |

补充 forcewake 范围观察：
- 在 [`intel_uncore.c:1271-1279`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/intel_uncore.c#L1271-L1279) 中，VLV 的 `__vlv_fw_ranges[]` **未包含 `0x4000-0x4fff`**（而紧邻的 `__chv_fw_ranges[]` [`L1281-L1283`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/intel_uncore.c#L1281-L1283) 明确把 `0x4000-0x4fff` 标为 `FORCEWAKE_RENDER | FORCEWAKE_MEDIA`）；同时 `0x22080` 落在 `__vlv_fw_ranges[]` 的 `0x22000-0x23fff`（`FORCEWAKE_MEDIA`）内。
- 调用链上，[`intel_gt_resume()`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt_pm.c#L241-L281) 在调用 `intel_engine_resume()`（进而进入 `xcs_resume()` 与 `set_hwsp()` 的 `intel_uncore_write_fw`）期间全程持有 `FORCEWAKE_ALL`。因此，即便 `__vlv_fw_ranges` 未列出 `0x4000-0x4fff`，Linux 启动时也处于双域唤醒状态；不能据此断定 `0x4080`/`0x4280` 在关闭 forcewake 时一定安全读写。

## 3. 硬件状态页（HWSP）与项目私有完成记录（`receipts`）的区别

两者承担不同职责，不可混为一谈：

- **项目私有 `receipts` 页**（[engine/j19_engine.c](../engine/j19_engine.c)）：
  - BCS 通过 `MI_FLUSH_DW`（QWord 写入、GGTT 位 `0x13004002`）把 `(seq, epoch)` 写入 `q->address + 64`。
  - RCS 通过 `PIPE_CONTROL`（QWord 写入、GGTT）把 `(seq, epoch)` 写入 `q->address + 0`。
  - 两处均使用显式 GGTT 绝对地址，**不走 `MI_STORE_DWORD_INDEX` 或 HWSP 索引写入**。
- **Linux v6.6 Gen7 的 HWSP 用法**（[`gen6_engine_cs.c:353-422`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/gen6_engine_cs.c#L353-L422)）：
  - RCS `gen7_emit_breadcrumb_rcs`（[`L353-L373`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/gen6_engine_cs.c#L353-L373)）：使用 `PIPE_CONTROL_QW_WRITE | PIPE_CONTROL_GLOBAL_GTT_IVB` 直接向 GGTT 地址写入 `seqno`。
  - BCS/XCS `gen7_emit_breadcrumb_xcs`（[`L393-L422`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/gen6_engine_cs.c#L393-L422)）：使用 `MI_FLUSH_DW_OP_STOREDW | MI_FLUSH_DW_STORE_INDEX | MI_FLUSH_DW_USE_GTT` 写 HWSP 的 `I915_GEM_HWS_SEQNO_ADDR`，随后执行 32 次 `MI_STORE_DWORD_INDEX`（`GEN7_XCS_WA`）和一次空 `MI_FLUSH_DW`。
- **为何即使私有 `receipts` 独立，HWSP 仍不可忽略**：
  - [PRM 2c p.159](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=159) `HWSTAM`（`02098h`）：未屏蔽的中断状态位会向 HWSP 发起 PCI 写周期（Linux 在 `ring_setup_status_page` 写入 `~0u` 屏蔽）。
  - [PRM 2c pp.274-275](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=274) `RING_BUFFER_CTL[2:1]`：`MI_AUTOREPORT` 启用时会向 HWSP 写入 HEAD（本项目要求 `RING_CTL == 1`，禁用自动汇报）。
  - [PRM 2c p.107](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=107) `GAB_ERR_REPORT[7]`：BCS HWSP 的 GGTT 翻译失效会记录错误位。
  - 若 `0x4080`/`0x4280` 指向未映射或被他人占用的页面，即便不用索引写也可能产生异常写回或故障位。

## 4. 初始上下文 / dummy workload、电源与 forcewake 前提

### 4.1 PRM 的带条件原文要求（切勿泛化为全平台/全场景结论）

- [PRM 2c p.275](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=275)（`RING_BUFFER_CTL` bit 0 Programming Notes）明确限定场景为 **启动、待机、休眠或复位后首次启用渲染引擎（render engine）环缓冲区时**：
  1. 必须置位 Force Wakeup 防止 GT 进入 C6。
  2. 必须派发初始化负载（dummy context）以建立默认渲染状态，保证后续省电/RC6 切换保存与恢复一致状态；3D 状态中的间接指针必须指向有效显存；**仅当 `GFX_MODE` 启用 PPGTT 时**才需在初始化负载中编程 `PP_DCLV` 和 `PP_DIR_BASE`。
  3. 必须在初始化块中或之后完成经 CPU 的 MMIO 初始化，使状态可被后续上下文保存/恢复。
  4. 有效状态就绪后释放 Force Wakeup 以允许进入 C6。
- [PRM 2c p.160](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=160)（`HWS_PGA` Programming Notes）：写该寄存器后必须向 Render command streamer 派发负载。**未说明仅启用 BCS（不启用 RCS）时是否仍必须向 RCS 派发负载**——保留为未决问题。

### 4.2 Linux `v6.6` 的平台分支区分

| 分类 | 机制 / 条件 | 固定版本源码行号 | 对 VLV 的含义 |
|---|---|---|---|
| **Valleyview 专用** | 双域 forcewake（Render `0x1300b0/b4`、Media `0x1300b8/bc`）与范围表 | [`intel_gt_regs.h:1555-1558`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt_regs.h#L1555-L1558)、[`intel_uncore.c:1271-1279`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/intel_uncore.c#L1271-L1279) | 不可套用 IVB MT 单域唤醒 |
| **Valleyview 专用** | `VLV_GTLC_WAKE_CTRL`（`RENDER_CTX_EXISTS` bit 25、`MEDIA_CTX_EXISTS` bit 24） | [`intel_gt_regs.h:1543-1545`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt_regs.h#L1543-L1545)、[`vlv_suspend.c:395-397`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/vlv_suspend.c#L395-L397) | 反映 Render/Media 电源上下文存在位，可在真机只读核对 |
| **Valleyview 专用** | `VLV_PCBR`（`VLV_DISPLAY_BASE + 0x2120`）指向 stolen memory 中 24 KiB 电源上下文，RC6 初始化与启用分支 | [`i915_reg.h:1041-1042`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/i915_reg.h#L1041-L1042)、[`intel_rc6.c:315-367`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_rc6.c#L315-L367)、[`L397-L422`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_rc6.c#L397-L422)、[`L617-L618`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_rc6.c#L617-L618) | BIOS 若已设置 `VLV_PCBR` 则沿用，未设置时 Linux 从 stolen memory 分配；本项目尚未接管 RC6 |
| **Valleyview 专用** | VLV 专用 GT/上下文 workaround（如 `WaForceL3Serialization:vlv`、`WaDisableEarlyCull:vlv`） | [`intel_workarounds.c:1088-1091`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_workarounds.c#L1088-L1091)、[`L1855-L1856`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_workarounds.c#L1855-L1856)、[`L2761-L2764`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_workarounds.c#L2761-L2764) | 必须独立核对，不能照搬 IVB 表 |
| **Gen7 共用（VLV 命中）** | 非 execlist legacy ring submission（`vlv_info` 未置 `has_logical_ring_contexts`）与 GGTT-pinned HWSP（未置 `hws_needs_physical`） | [`i915_pci.c:373-388`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/i915_pci.c#L373-L388)、[`intel_engine_cs.c:1113-1128`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_engine_cs.c#L1113-L1128)、[`L1482-L1491`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_engine_cs.c#L1482-L1491) | VLV 走 legacy ring，`set_hwsp` 写 `0x4080`/`0x4280` |
| **Gen7 共用（VLV 命中）** | `flush_cs_tlb()`（`RING_INSTPM` `TLB_INVALIDATE \| SYNC_FLUSH`） | [`intel_ring_submission.c:116-143`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L116-L143) | 仅 `IS_GRAPHICS_VER(6, 7)` 且要求环已空闲 |
| **Gen7 共用（VLV 命中）** | 仅 `RENDER_CLASS` 读取 `GEN7_CXT_SIZE`（`0x21a8`）并用 `MI_SET_CONTEXT` 切换上下文；仅 `RENDER_CLASS` 发射 `gen7_null_state` 录制默认上下文 | [`intel_gt_regs.h:230-238`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt_regs.h#L230-L238)、[`intel_engine_cs.c:295-301`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_engine_cs.c#L295-L301)、[`intel_ring_submission.c:717-775`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L717-L775)、[`L937-L955`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L937-L955)、[`intel_gt.c:526-600`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt.c#L526-L600)、[`L731`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gt.c#L731)、[`intel_renderstate.c:15-32`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_renderstate.c#L15-L32)、[`L209-L237`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_renderstate.c#L209-L237) | 仅 RCS0 使用逻辑渲染上下文和 `gen7_null_state`；`BCS0` 没有对应的 `MI_SET_CONTEXT` 或 `gen7_null_state` |
| **Gen7 共用（VLV 命中）** | `gen7_setup_clear_gpr_bb` 中 `IS_IVB_GT1 \|\| IS_VALLEYVIEW` 分支设置 `HIZ_RAW_STALL_OPT_DISABLE` | [`gen7_renderclear.c:399-405`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/gen7_renderclear.c#L399-L405) | 与 IVB GT1 共享部分渲染 WA，但不可推断其他 WA 相同 |
| **Ivy Bridge 专用（禁止照搬）** | `IS_IVYBRIDGE` 上下文 `I915_CACHE_L3_LLC`（注释明示 VLV 无 L3 PTE 控制位） | [`intel_ring_submission.c:538-554`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L538-L554) | VLV 无 LLC，不得设置 |
| **Ivy Bridge 专用（禁止照搬）** | `HAS_L3_DPF`、`has_rc6p = 1`、`ivb_gt_workarounds_init` | [`i915_pci.c:324`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/i915_pci.c#L324)、[`L370`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/i915_pci.c#L370)、[`intel_ring_submission.c:1167`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L1167)、[`intel_workarounds.c:1857-1858`](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_workarounds.c#L1857-L1858) | VLV 专用路径完全不同 |

## 5. 四类结论清单

### 已有证据
- RCS 的 HWSP 基址寄存器在 PRM Vol 2c（p.130 `GAM_HWSP_REG`、p.160 `RCS_HWS_PGA`）与 Linux v6.6（`RENDER_HWS_PGA_GEN7`）中一致为 `0x4080`。
- Linux v6.6 在 `GRAPHICS_VER == 7`（含 VLV）下使用 `0x4280`（`BLT_HWS_PGA_GEN7`）配置 BCS0 HWSP，与 PRM Vol 2c p.108（`GAB_HWSP_REG`）命名和用途一致；VLV 采用 legacy ring submission 和 GGTT-pinned HWSP。
- Linux v6.6 的初始默认上下文（`gen7_null_state`、`GEN7_CXT_SIZE`、`MI_SET_CONTEXT`）仅作用于 `RENDER_CLASS`/RCS0，且 PRM p.275 的 `PP_DCLV`/`PP_DIR_BASE` 条件仅在启用 PPGTT 时成立。
- J1900XP 的 `receipts` 页采用显式 GGTT QWord 写回，与 HWSP 索引写入分离。
- VLV 必须使用 Render/Media 双域 forcewake（`0x1300b0/b4`、`0x1300b8/bc`），不能套用 IVB 的 L3/LLC 或单域 wakeup 逻辑。

### 仍属假设
- `0x4280` 与 `0x22080` 在真实 `8086:0F31` 硬件上的物理关系（独立寄存器、别名、镜像还是未连线/保留槽位）尚未证实。
- 仅启用 BCS（不启动 RCS）时是否仍受 PRM p.160“写 `HWS_PGA` 后向 Render CS 派发负载”约束。
- 关闭 forcewake 后直接读取/写入 `0x4080`、`0x4280` 的安全行为（Linux `__vlv_fw_ranges` 未列出 `0x4000-0x4fff`，但启动流程处于 `FORCEWAKE_ALL`）。
- 真实 HP t628 BIOS 启动后的 `VLV_PCBR`、`VLV_GTLC_WAKE_CTRL` 存在位、RC6 状态以及 `0x209c`/`0x2209c`/`0x20c0`/`0x220c0`/`0x229c`/`0x2229c` 初始值。

### 真机可先只读核对
- 在取得合法 BAR0 映射并确认独占/不破坏显示的前提下，只读记录：`0x4080`、`0x4280`、`0x22080`（仅对照初始值，不写）、`0x24094`（`GAB_ERR_REPORT`）、`0x2098`（`HWSTAM`）、`0x21a8`（`GEN7_CXT_SIZE`）。
- 只读记录环初始状态：`0x2030..0x203c`、`0x22030..0x2203c`、`0x209c`/`0x2209c`、`0x20c0`/`0x220c0`、`0x229c`/`0x2229c`。
- 只读记录电源与上下文存在位：`VLV_GTLC_WAKE_CTRL`（`0x130090`，含 bit 25/24）、`VLV_GTLC_SURVIVABILITY_REG`（`0x130094`）、`VLV_PCBR`（`0x182120`）、`0x1300b0`/`b4`/`b8`/`bc`。
- 记录机器是否由 BIOS 启用 RC6 或留下非空 `HEAD != TAIL` 环状态，区分冷启动与 S3/休眠恢复。

### 现阶段不能做
- **不要**在真实 `0F31` 上试写 `0x4080`、`0x4280` 或 `0x22080`，也不要依据本文编造硬件写入/启动顺序。
- **不要**把安装版 `Screen.link` 接到私有后端或开放 `DDCAPS_3D`、D3D8/9 能力查询。
- **不要**把 Linux 的 `FORCEWAKE_ALL` 初始化、IVB 的 `I915_CACHE_L3_LLC`/`HAS_L3_DPF`/`has_rc6p` 或 `gen7_emit_breadcrumb_xcs` 的 `GEN7_XCS_WA` 直接当作已验证的 XP 内核路径。
- **不要**在未确认 BIOS `VLV_PCBR`、独占所有权、DMA 停机与超时恢复之前向真实 RCS 或 BCS 提交任何负载。
