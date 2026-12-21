# J1900 的 XP 驱动能否沿用 Ivy Bridge 的 3D 实现

**工程结论**　继续开发 Valleyview 原生 XPDM 驱动，复用已经核对的 Gen7 指令和状态格式。保留 Intel XP 驱动作为接口和行为对照。暂不把现成 Intel DLL 接到自研微型端口，也不将其放入发布包。下文区分可直接核实的结果、据此作出的判断和需要实机的工作。

## 线索复核

- [MSFN 原帖](https://msfn.org/board/topic/186803-xp-on-j1900-what-is-needed/)中，roytam1 在 2025-05-27 转述了一个传闻，未附文件。5 月 31 日的成功反馈紧跟 USB 3.x 修复包，说明外设恢复。2026-03-14 作者在[同一主题的后续回复](https://msfn.org/board/topic/186803-xp-on-j1900-what-is-needed/page/2/#comment-1286327)明确区分 Valleyview，表示 Ivy Bridge 驱动不能驱动它。[第二页存档](https://web.archive.org/web/20260614010509/https://msfn.org/board/topic/186803-xp-on-j1900-what-is-needed/page/2/)还显示，3 月 21 日 Start Me Up 说测试了 E3815，没有使用 J1900。Dietmar 提出修改设想，没有提交驱动或运行结果。不能从这些讨论推断所有深度移植均不可能。
- [MSFN 早期 Bay Trail-M 讨论](https://msfn.org/board/topic/178362-installing-windows-xp-on-bay-%EF%BB%BFtrail-m%EF%BB%BF-cpu/page/2/)出现相同的 0F31 设备 ID 和借用 Win7 INF 的建议。没有找到能复核的 XP HAL 结果。[VOGONS 同类求助](https://www.vogons.org/viewtopic.php?p=752493#p752493)、[Win-Raid X551MA](https://winraid.level1techs.com/t/installing-windows-xp-on-an-asus-x551ma/31062)涉及 XP 安装和驱动需求。[Win-Raid 的 HD 4000 项目](https://winraid.level1techs.com/t/offer-intel-hd-graphics-4000-dxva1-hardware-video-decoding-on-xp/121069)研究 Ivy Bridge 的视频解码，不能用于验证 0F31 的 Direct3D。
- 俄语 [4PDA](https://4pda.to/forum/index.php?showtopic=200978&st=3260) 有 J1900 安装显卡驱动报错的用户记录，[后续讨论](https://4pda.to/forum/index.php?showtopic=200978&st=3620)也区分了安装 XP 和驱动显卡。中文[数码之家](https://www.mydigit.cn/forum.php?mod=viewthread&tid=357275)介绍 J1800 安装 XP，未提供 J1900 硬件加速记录。[Intel 嵌入式支持讨论](https://community.intel.com/t/j1900-motherboard-and-posready-2009/7512/1)也没有提供 Bay Trail 的 POSReady 2009 图形驱动。
- 另查 GitHub 仓库和代码索引、Internet Archive 条目、网页快照及中文无忧启动等公开内容。检索词包括 J1900、J1800、Bay Trail、Valleyview、0F31、igxp32.inf、XPDM、Ivy Bridge mod 和对应的中文、俄文组合。没有找到可下载且同时具备版本、校验值与可复现实机结果的魔改包。私有仓库、未索引或失效附件不在可核实范围内。

## 两个 Intel 官方包的对照

在开发机上下载，先比对 Intel 公布的 SHA-256，再解包读取 INF、版本信息和 PE 导入导出表。没有启动安装程序，没有加载、修改或分发厂商代码。

| 对照项 | [XP 32 位 14.51.11.5437](https://www.intel.com/content/www/us/en/download/16543/intel-hd-graphics-driver-for-windows-xp-exe.html) | [32 位 15.33.53.5161](https://www.intel.com/content/www/us/en/download/18606/intel-graphics-driver-for-windows-15-33.html) |
|---|---|---|
| 文件 | winxp_145111.exe | win32_15.33.53.5161.zip |
| SHA-256 | `fdc6d0e34def0dc008c35a9822e7554ca6b53aaf3f7cc021bab73d3d6817554e` | `5ac95a86a5e0151b78b8a4e75376139752e13e114da396427a189161b7721d5c` |
| INF | igxp32.inf，DriverVer 6.14.10.5437，仅列 13 个 SNB/IVB ID，IVB 为 0152/0156/015A/0162/0166/016A | igdlh.inf，DriverVer 10.18.10.5161，NTx86.5.1 段为空。NTx86.6.1 中 0162 走 iIVBD_w7，0F31 走 iVLV2M_w7 |
| 栈 | igxpmp32.sys，InstalledDisplayDrivers 指向 igxprd32 | igdkmd32.sys，UserModeDriverName 包含 igdumdim32.dll 等。XP 没有这套 WDDM 运行环境 |

5437 的 readme 头部将内部版本写成 6.14.11.5437，本项目按 Intel 下载页和 INF 记作 6.14.10.5437。两个包均不能证明不存在别的 OEM 版本。后者同时包含两代适配路径，说明可以共享源码和发布包，但无法由此推出其 Win7 DLL 可以加载到 XP。

### 独立的 DirectDraw DLL 有多大用处

| XP 模块 | 实测导入或导出 | 可得结论 |
|---|---|---|
| igxpmp32.sys | 44 个 VIDEOPRT、116 个 NTOSKRNL、10 个 HAL 导入项 | 对照内核依赖，不能用导入表判断内部是否有某一 PCI ID 的初始化路径 |
| igxprd32.dll | 25 个 WIN32K 导入项，含 EngLoadImage、EngFindImageProcAddress、EngDeviceIoControl | 支持运行时查找和端口请求。静态导入表不够还原实际调用图 |
| igxpgd32.dll | 导出 DrvEnableDriver、OsDeviceIoControl 等 | 有图形设备的驱动入口和辅助接口 |
| igxpdv32.dll | 导出 GHALGetFctTable、GmmGetFctTable、GmmCreateContext 等 | 可以定位私有硬件层和内存管理边界。表项布局及生命周期未由导出名称给出 |
| igxpdx32.dll | 导出 DrvGetDirectDrawInfo、DrvEnableDirectDraw、DrvDisableDirectDraw，导入 30 个 WIN32K 项 | 值得对照 DD 初始化逻辑。没有可直接调用的独立 D3D9 渲染库接口 |

XP 中可通过 [GetDriverInfo](https://learn.microsoft.com/en-us/windows/win32/api/ddrawint/nc-ddrawint-pdd_getdriverinfo) 及 [D3DHAL_CALLBACKS3](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_callbacks3) 交付回调，因此不能因为没有名为 D3D 的导出就断言厂商没有 3D 功能。反过来，三个公开入口也没有规定 Intel 私有 PDEV、对象句柄、函数表、分配器、上下文、缓存策略和微型端口请求的内部布局。这些均需有匹配的生产者和消费者。

**移植评估**　若获得匹配的源代码或有文档的私有接口，可以进一步评估保留状态翻译、着色器生成与上层资源管理。现有二进制的边界证据不足以保证仅替换微型端口就能工作。直接让它用 IVB 假设管理 VLV 的页表或时钟，可能在第一次绘制前即失败。以现有资料，无法量化节约的工时。这里只验证接口存在性，没有声称掌握私有调用约定。

## 硬件逐项对照

下表中的 Linux 版本固定为 v6.6，Mesa 固定为 22.3.6。它们用于交叉核对硬件语义，Windows 仍需自行实现内存归属、锁、DMA 与驱动回调。

| 部分 | 公开实现与手册证据 | 对本项目的影响 |
|---|---|---|
| 设备初始化 | [i915 平台表](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/i915_pci.c#L315-L391)同属 Gen7，VLV 独立标记为低功耗平台，RCS0/VCS0/BCS0，GGTT 不一致。两者均列出 31 位别名 PPGTT 和 40 位 DMA 掩码 | 只接受核实的 0F31 和已分配 BAR。离线 DMA 计划暂限 4 GiB 以下。不能把 40 位能力视为 XP 已提供相应 DMA 授权 |
| 执行资源与 3D | [Mesa 设备表](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-22.3.6/src/intel/dev/intel_device_info.c#L224-318)的 IVB GT1、GT2 和 BYT 共享 GFX7_FEATURES，分别配置 6、12、4 EU。BYT 关闭 LLC，计算线程上限 32，IVB 两档为 36、64 | 可复用 [Gen7 XML](https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-22.3.6/src/intel/genxml/gen7.xml) 对应的字段和顶点布局，须重新选定线程、URB、缓存和工作区参数 |
| MMIO、唤醒 | [VLV 唤醒范围](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/intel_uncore.c#L1271-L1279)与[入口分支](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/intel_uncore.c#L2361-L2409)分开 Render 和 Media 的请求与确认，IVB 探测 MT 唤醒 | 不能给全部 MMIO 地址统一加偏移。当前只有模式设置后的显示寄存器只读比对，无 GT 写入 |
| GGTT 与缓存 | [两套 PTE 编码](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ggtt.c#L1053-L1090)和[位定义](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_gtt.h#L76-L92)。IVB 用缓存层级编码。BYT 将位 1 用作可写，i915 还使用位 2 表示 CPU 缓存侦听。[VLV PRM 第 5 卷第 21–22 页](https://cdrdv2-public.intel.com/690888/intel-os-gfx-prm-vol5-memory-views.pdf#page=21)将全局项位 2 列为保留 | 保留分歧。自研编码器目前只生成位 2 为零的计划，不接受任意现存 PTE。未实现缓存切换、实际写页表或 TLB 失效 |
| 命令环 | [i915 legacy ring](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L535-L558)专门排除 VLV 对 IVB L3 页表控制位的使用。[第 6 卷](https://cdrdv2-public.intel.com/690889/intel-os-gfx-prm-vol6-command-stream-programming.pdf)说明命令流机制 | 用于测试的 4 KiB 队列验证回绕、超时和代次。尚未配置真实 HWS、环首尾或上下文切换 |
| 提交与完成 | [RCS 与 BCS 选择不同刷新及完成路径](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_ring_submission.c#L1167-L1228)。[VLV PRM 2b](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=462)给出 MI_FLUSH_DW | 二维用带完成标记的模型。3D 仍缺完整管线、VS/PS、引擎间同步和实际提交，不能把二维队列直接当作渲染队列 |
| 中断 | [VLV 分支](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/i915_irq.c#L251-L333)检查 VLV_IIR、GTIIR、PMIIR 和 PIPESTAT。[IVB 分支](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/i915_irq.c#L430-L473)有 DEIIR 及南桥处理 | 需独立实现屏蔽、确认和超时恢复。现有微型端口没有注册 GPU ISR |
| 电源管理 | VLV 有[专门的 RC6 初始化](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_rc6.c#L315-L360)、[经 P-unit 调频](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/gt/intel_rps.c#L819-L847)及 [IOSF 旁带](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/vlv_sideband.c) | 不套用 IVB 的电源序列。当前不承诺休眠恢复，首次提交前须验证接管与退出 |
| 显示、时钟 | [显示设备表](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/display/intel_display_device.c#L363-L390)中 IVB 有 A/B/C 三管线，VLV 有 A/B 和 [0x180000 显示偏移](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/display/intel_display_reg_defs.h#L13)，还有[VLV DPLL、DPIO 编程](https://github.com/torvalds/linux/blob/v6.6/drivers/gpu/drm/i915/display/intel_dpll.c#L1630-L1660) | 已有 VBE 路径和双管线只读检查与此相符。实际输出、主板布线和 BIOS 模式仍待 T628 验证 |

## 下一步的判据

1. 对来历可核实的新包先记录散列、目标 ID 和操作系统段，对比已知官方文件及 PE 依赖。仅改 INF 的结果归入安装实验。独立保留可启动系统和恢复介质。
2. 先用 T628 记录固件、PCI ID 和原有驱动的行为。新驱动先验证模式、复位和回滚。再在已确认所有权的独立离屏页上测试一个有界二维填充。必须记录实际引擎进度、完成序号、像素及保护区，验证超时和恢复，才考虑连接 DirectDraw。
3. 原生 D3D9 还需要 XP 上下文和资源回调、实测 DP2 数据、着色器、渲染状态、深度和混合、纹理、同步与显示。要求实际 RCS 完成与读回一致、关闭软件回退、游戏真实场景复测，并在 SP2 和 SP3 上分别验证。桌面、接口枚举、CPU 模型、单次 API 返回或非目标显卡测试都不满足这一判据。
