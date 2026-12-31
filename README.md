# J1900XP · Intel HD Graphics 核显驱动

[0.4.0 实验预览](https://github.com/AkihaZhang/J1900XP-Intel-HD-Graphics-Driver/releases/tag/v0.4.0-alpha.1) · [HP t628 测试清单](docs/HP-t628.md) · [离线构建检查](https://github.com/AkihaZhang/J1900XP-Intel-HD-Graphics-Driver/actions/workflows/check.yml)

开发入口　[Agent 交接指南](agent.md) · [当前进度与待办](docs/PROGRESS.md#继续开发入口) · [从源码复现](#从源码复现) · [Ivy Bridge 调查](docs/IVB-VLV.md)

目标是让 J1900 在 Windows XP SP2/SP3 32 位下使用原生 DirectDraw 和 Direct3D 9 硬件加速运行游戏。当前可安装驱动仅启用单屏 GDI 显示。**DirectDraw 和 Direct3D 回调已进入显示 DLL，真实 GPU 后端尚未接通。** 已交叉编译并通过离线测试，未在真实 XP、J1900、实体显示器上验证。1080p 仅是测试数据中的一种分辨率。

**建议从检测工具包开始。** 安装驱动前先检查设备 ID 和显卡 BIOS 模式。HP t628 是计划测试的机型，目前没有已验证的主板。未签名的内核驱动可能导致黑屏、蓝屏或无法启动。

## 0.4.0 实验预览

| 下载 | 内容 |
|---|---|
| [独立检测包](https://github.com/AkihaZhang/J1900XP-Intel-HD-Graphics-Driver/releases/download/v0.4.0-alpha.1/J1900XP-0.4.0-diagnostics.zip) | 6 个 XP 检测程序、DOS 固件查询和开发机预检脚本，可直接测试当前驱动 |
| [开发包](https://github.com/AkihaZhang/J1900XP-Intel-HD-Graphics-Driver/releases/download/v0.4.0-alpha.1/J1900XP-0.4.0-XP-SP2-SP3-x86-dev.zip) | 完整源码、构建记录、检测包内容与单独存放的实验性 GDI 驱动 |

- [DirectDraw 回调](hal/README.md)支持 RGB565 和 32 位离屏表面的填充、普通及色键复制、点采样缩放。新增系统内存与受控显存之间的同步复制。
- [D3D9 命令](dp2/README.md)支持部分顶点和索引缓冲操作、单纹理、目标切换、Alpha 比较、裁剪、D16 深度、颜色填充与过滤复制。新增受限的 `vs_2_0`、`ps_2_0` 字节码翻译、顶点声明、常量与纹理上传。仅在离线回放中验证。
- [诊断工具](d3dtest/README.md)新增 `j19shader.exe`，用两次绘制检查顶点和像素程序与常量变化。`j19dd7.exe` 在硬件报告相应能力时检测 2 倍放大。
- [离屏后端](hal/README.md)连接私有 DMA 内存、GGTT、双引擎命令环与回收流程。平台服务由测试提供，仍缺真实设备初始化和恢复。
- [开发存档](docs/PROGRESS.md)记录阶段成果、证据和限制。所有加速操作均需真实设备验证。
- [Ivy Bridge 魔改驱动线索与技术对照](docs/IVB-VLV.md)记录了原帖后续、两个 Intel 官方包的实测差别以及继续开发 Valleyview 原生实现的理由。
- [XP 导入与转发检查](compat/README.md)使用 SP2、SP3 服务包的真实导出表建立基线，后续构建遇到未经检查的新依赖会失败。

## main 分支后续进展

以下改动仅在主线源码中，未包含在 0.4.0 下载包中。实际设备仍未开放加速。

- 像素程序翻译新增分量重排、取负、写掩码、点积、乘加和线性插值。新增 [j19tex.exe](d3dtest/README.md) 检测纹理上传、采样和着色结果，主线共有七个 XP 工具。
- [D3D9 事件查询](hal/README.md#direct3d-9-事件查询)按作业序号跟踪渲染与复制进度。测试平台提供模拟完成记录。
- [双域唤醒和寻址检查](engine/README.md#valleyview-双域唤醒与写入检查)在私有后端核对唤醒应答、FIFO 余量、GGTT 和常量地址。模式改变时停止提交。

## XP SP2 和 SP3

最低目标是 SP2，默认以 SP2 为构建基线。同一套 x86 驱动面向 Windows NT 5.1。构建分别使用 `NTDDI_VERSION=0x05010200` 和 `0x05010300`，并逐字节比较结果。INF 以 [NTx86.5.1 为起点、NTx86.5.2 空段为上限](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-manufacturer-section)。INF 不能区分 XP 的服务包，不建议使用 SP1 或更早的系统。尚未验证 SP2 或 SP3 实机安装。

检测工具接受 SP2 和 SP3 原生 x86。微软的[运行库说明](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/directx-setup-for-game-developers#directx-runtime)确认 SP2 已含 DirectX 9.0c 核心组件。工具只使用系统 D3D9 接口，不依赖额外的 D3DX。

## 当前可用内容

| 目录 | 作用 | 验证范围 |
|---|---|---|
| `driver/` | XPDM 视频微型端口、GDI 显示 DLL、设备安装 INF | 两个 x86 二进制的入口、回调、IOCTL、模式切换与失败清理在模拟环境运行 |
| `probe/` | XP 硬件清单，记录主板、BIOS、PCI ID、驱动和显示模式 | PCI 与 EDID 解析器使用合成数据测试 |
| `vbecheck/` | FreeDOS 实模式视频 BIOS 查询，独立于 XP | COM 文件在模拟 BIOS/DOS 下运行 |
| `d3dtest/` | 只申请 HAL 和硬件顶点处理的 D3D9 测试程序 | EXE 在模拟 Win32 和 D3D9 下运行，不能证明 GPU 执行 |
| `ddrawtest/`、`ddraw/` | 硬件接口请求、两块视频表面填充与复制、逐像素读回 | x86 EXE、模拟 DD7 运行库、x86 HAL 和 CPU 命令模型 |
| `gtt/`、`gen7/`、`submit/` | GGTT 分配与页表计划、二维命令、环形队列与超时恢复 | 受控地址、模拟提交与 CPU 像素模型 |
| `preflight/` | 在开发机核对 XP 与 FreeDOS 两份报告 | 使用合成 PCI 数据和模拟固件下的 DOS 真实输出 |
| `dp2/`、`gen7draw/` | 解析 XP DP2 命令，编码顶点缓冲、布局、三角形、视口和渲染目标片段 | 已链接到显示 DLL，执行仅在离线模型验证 |
| [hal/](hal/README.md) | XPDM 回调表、资源、上下文、暂存锁和双引擎提交 | x86 代码通过模拟平台联调，安装版未接入实际设备 |
| [gen7pipe/](gen7pipe/README.md)、[engine/](engine/README.md) | EU 程序、RCS 渲染批次和 BCS 复制命令 | 通过离线状态和顺序检查，硬件未执行 |
| `tests/` | x86 二进制模拟、来自测试程序的顶点和离线编码器联调 | 模拟运行库连接 EXE 和 HAL，缺少真实 XP 图形栈 |

### 驱动会做什么

- INF 只匹配 `PCI\VEN_8086&DEV_0F31`。这个 ID 属于 Valleyview，不能仅凭它识别 CPU 型号。当前没有目标主板数据。微型端口还核对 PCI 显示类别、VGA 状态、BAR 地址与 PnP 分配的资源范围。
- 依赖传统视频 BIOS 的 VBE 2.0/3.0。固件负责设置时序和输出。只接受符合约束的 16 位 RGB565 或 32 位 XRGB8888 线性模式。要求起址按 4 KiB 对齐，行距按 64 字节对齐。刷新率取固件默认值。当前不编程 HDMI、VGA、DP 时钟或 PHY，不提供无 CSM 的纯 GOP 路径。
- 完成 BIOS 模式设置后，只读检查 Valleyview 的 A/B 显示管线和主平面，核对活动状态、像素布局、宽高、行距、偏移和表面基址。检查失败时拒绝映射，并尝试退回 BIOS 文本模式。固件可能报告可用模式却无法通过检查，黑屏或系统崩溃风险仍存在。
- 映射只覆盖当前模式所需字节。GDI 使用系统管理的位图进行软件绘制。活动主表面的简单填充和同表面复制由 CPU 处理，复杂裁剪、调色和其他操作交回 GDI。不写 GPU 命令环，不重设 GTT，不刷固件，不替换系统 VGA 驱动。设置显示模式本身会改变硬件状态。不支持多屏、热插拔、睡眠恢复、DOS 全屏、DirectDraw 硬件加速、Direct3D HAL、OpenGL ICD、视频硬解。

## 取得设备后

**先采集，再决定是否加载驱动。** 参考[独立工具说明](docs/TOOLS.txt)和 [t628 清单](docs/HP-t628.md)。在 XP 正常启动且使用原有驱动时运行 `j19probe.exe`、`j19dd7.exe`、`j19d3d.exe`、`j19scene.exe`、`j19depth.exe` 和 `j19shader.exe`，记录实际视频接口。使用主线构建时再运行 `j19tex.exe`。确有需要时，在 FreeDOS 实模式下运行 `J19VBE.COM`。如未找到匹配硬件、可用 VBE 线性模式或可恢复的测试环境，请不要强制安装。诊断程序不依赖本驱动。通用虚拟显卡无法验证真实 0F31 寄存器。

本包中的驱动未签名，也未通过微软认证。仅用于可还原的离线测试机。先保留能启动的原系统整盘镜像、原驱动和恢复介质，确认有办法在黑屏时还原系统。只接一台显示器，首次测试期间避免待机、休眠和拔插。若以后准备真机测试，使用设备管理器的“更新驱动程序”及“从磁盘安装”，选取实验目录中的 `j19.inf`。选择前核对硬件 ID，不修改 INF 绕过匹配，不将实验文件覆盖到系统 VGA 驱动。安装后先确认设备状态、默认桌面与重启，再逐项切换实测可用的模式。异常时从 F8 安全模式回滚或卸载实验驱动，无法进入系统时还原镜像。回滚并非一定成功。

## 从源码复现

以下步骤在 macOS 或 Linux 开发机执行。进入含 `build.py` 的目录。需要 Python 3.10 或以上、系统 C 编译器、POSIX shell 和 [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215)。本次使用 20261215 macOS universal 版，版本信息来自下载包，工具链未随项目分发。将下方路径改为工具链解压目录，目录内应有 `bin` 和 `i686-w64-mingw32/lib`。

```sh
export LLVM_MINGW=/absolute/path/to/llvm-mingw
python3 -m venv .venv
.venv/bin/python -m pip install -r requirements.txt
.venv/bin/python verify.py
```

`verify.py` 依次构建并检查 SP2 与 SP3。需要单次构建时，先执行 `XP_SP=2 .venv/bin/python build.py` 或 `XP_SP=3 .venv/bin/python build.py`，再执行 `.venv/bin/python check.py`。

`build/` 中的 j19mp.sys、j19disp.dll、j19.inf 构成一组。j19probe.exe、j19dd7.exe、j19d3d.exe、j19scene.exe、j19depth.exe、j19shader.exe、j19tex.exe、j19vbe.com 是独立工具。`trace.pe`、`trace_dd.pe`、`hal.pe` 与 `owner.pe` 是测试专用函数容器，不能安装或直接运行。构建脚本校验 x86 目标、子系统版本、校验和、导入库和重定位信息。驱动通过 LLVM-MinGW 的 DDK 头文件和导入库构建，未使用微软原版 XP DDK、Verifier 或 WHQL 工具做验证。项目自带的 NT 图形接口头仅覆盖当前用到的声明。`hal/abi.c` 对关键大小和偏移做编译期检查。

`check.py` 运行 C 单元测试和 Unicorn 模拟。设置 `CC` 与 `CHECK_CFLAGS` 可为宿主 C 测试启用 ASan 和 UBSan。它们不检查 Windows 内核。测试中的 BIOS、PCI 资源、MMIO、GDI 和 D3D 接口为构造数据。`tests/test_trace.py` 读取 x86 诊断程序的绘图参数，按一种可能的格式构造 DP2，分配并固定模拟 GPU 区间、生成页表计划，用模拟二维队列执行清屏，再根据渲染目标、视口和顶点数据用 CPU 参考算法画三角形。这条链用于定位格式错误，未连接 XP 真实运行库或 GPU。

在干净的 Git 工作树中执行 `.venv/bin/python package.py`。脚本从 HEAD 导出已提交源码，重新执行两次构建与离线检查，再将两个 ZIP 写入 `outputs/`。安装包和检测包都附有 SHA256SUMS.txt。若仅使用解压后的无 Git 源码，请直接执行 `verify.py`。

## 距离原生 D3D9 还缺哪些工作

1. 先确认主板的 VBE、显示平面和实际映射。通过复位、分辨率来回切换和持续绘制测试后，再评估是否需要独立模式设置。
2. 在真机上验证电源域、内存归属、GTT、命令环、缓存同步、完成通知、超时和恢复。第一笔提交应使用独立的离屏缓冲，校验结果和边界。严禁将现有命令片段当作完整批次直接发送。
3. 完成 XP DirectDraw 与 Direct3D 回调、资源及上下文管理、能力协商、状态处理、着色器与渲染目标。按实现范围报告能力。通过三角形读回、明确的硬件完成记录、复位和目标游戏测试后，才能判断是否具备可用加速。

## 开发机核对报告

在解压后的检测工具包目录运行 `python3 preflight/j19_preflight.py j19probe.txt J19VBE.TXT`。请按保存位置调整两个输入路径。工具只输出平台、设备匹配状态和模式摘要。退出码 0 仅表示发现 800×600×32 默认模式候选，1 表示需复核模式或补充固件报告，2 表示 XP 报告不符或文件异常。没有任何一个返回值能证明可以安全安装或已有硬件加速。

## 参考

- [Intel Bay Trail / Valleyview 图形编程手册](https://www.intel.com/content/www/us/en/docs/graphics-for-linux/developer-reference/1-0/bay-trail.html)，第 5、7、9、10 卷和第 2 卷指令及寄存器表。
- [Linux i915 显示基址](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/i915/display/intel_display_reg_defs.h)、[主平面寄存器](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/i915/display/i9xx_plane_regs.h)和[显示管线寄存器](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/i915/i915_reg.h)用于核对地址与位域。
- 微软的 [VideoPortGetAccessRanges](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/video/nf-video-videoportgetaccessranges)、[VideoPortGetDeviceBase](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/video/nf-video-videoportgetdevicebase)、[VideoPortQueryServices](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/video/nf-video-videoportqueryservices)、[DrvEnableSurface](https://learn.microsoft.com/en-us/windows/win32/api/winddi/nf-winddi-drvenablesurface) 与 [DrvAssertMode](https://learn.microsoft.com/en-us/windows/win32/api/winddi/nf-winddi-drvassertmode)。
- 研究时参考了 [WINVBE 的 NT 驱动组织和构建方法](https://github.com/ages2001/WINVBE/tree/aca0a2c602f393c73e80c328ceea1a1f67ceda41/SRC/nt)。本包未分发 WINVBE 或 Intel 的预编译驱动。各离线模块的 README 另附具体依据。
