# J1900XP · Intel J1900 核显驱动

[0.1.0 实验预览](https://github.com/AkihaZhang/J1900XP/releases/tag/v0.1.0-alpha.1) · [HP t628 测试清单](docs/HP-t628.md) · [离线构建检查](https://github.com/AkihaZhang/J1900XP/actions/workflows/check.yml)

目标是让 J1900 在 Windows XP SP2/SP3 32 位下使用原生 Direct3D 9 硬件加速。当前驱动只实现单屏 GDI 显示路径，**未实现 GPU 提交或 Direct3D HAL**。已交叉编译并通过离线测试，未在真实 XP、J1900、实体显示器上验证。1080p 仅是测试数据中的一种分辨率。

**建议从检测工具包开始。** 安装驱动前先检查设备 ID 和显卡 BIOS 模式。HP t628 是计划测试的机型，目前没有已验证的主板。未签名的内核驱动可能导致黑屏、蓝屏或无法启动。

## XP SP2 和 SP3

同一套 x86 驱动面向 Windows NT 5.1。构建分别使用 `NTDDI_VERSION=0x05010200` 和 `0x05010300`，并逐字节比较结果。INF 以 [NTx86.5.1 为起点、NTx86.5.2 空段为上限](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-manufacturer-section)。INF 不能区分 XP 的服务包，不建议使用 SP1 或更早的系统。尚未验证 SP2 或 SP3 实机安装。

检测工具接受 SP2 和 SP3 原生 x86。微软的[运行库说明](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/directx-setup-for-game-developers#directx-runtime)确认 SP2 已含 DirectX 9.0c 核心组件。工具只使用系统 D3D9 接口，不依赖额外的 D3DX。

## 当前可用内容

| 目录 | 作用 | 验证范围 |
|---|---|---|
| `driver/` | XPDM 视频微型端口、GDI 显示 DLL、设备安装 INF | 两个 x86 二进制的入口、回调、IOCTL、模式切换与失败清理在模拟环境运行 |
| `probe/` | XP 硬件清单，记录主板、BIOS、PCI ID、驱动和显示模式 | PCI 与 EDID 解析器使用合成数据测试 |
| `vbecheck/` | FreeDOS 实模式视频 BIOS 查询，独立于 XP | COM 文件在模拟 BIOS/DOS 下运行 |
| `d3dtest/` | 只申请 HAL 和硬件顶点处理的 D3D9 测试程序 | EXE 在模拟 Win32 和 D3D9 下运行，不能证明 GPU 执行 |
| `gen7/` | Gen7 二维颜色填充和同表面复制命令 | 边界测试及 CPU 像素模型 |
| `dp2/`、`gen7draw/` | 解析六种受限的 XP 绘图命令，编码顶点缓冲、布局和三角形指令片段 | 仅离线测试，未链接到显示驱动 |
| `tests/` | x86 二进制模拟、来自测试程序的顶点和离线编码器联调 | 驱动测试和 3D 测试分开运行，没有真实的 XP 图形栈 |

### 驱动会做什么

- INF 只匹配 `PCI\VEN_8086&DEV_0F31`。这个 ID 属于 Valleyview，不能仅凭它识别 CPU 型号。当前没有目标主板数据。微型端口还核对 PCI 显示类别、VGA 状态、BAR 地址与 PnP 分配的资源范围。
- 依赖传统视频 BIOS 的 VBE 2.0/3.0。固件负责设置时序和输出。只接受符合约束的 32 位线性 BGRX 模式。要求起址按 4 KiB 对齐，行距按 64 字节对齐。刷新率取固件默认值。第一版不编程 HDMI、VGA、DP 时钟或 PHY，不提供无 CSM 的纯 GOP 路径。
- 完成 BIOS 模式设置后，只读检查 Valleyview 的 A/B 显示管线和主平面，核对活动状态、像素布局、宽高、行距、偏移和表面基址。检查失败时拒绝映射，并尝试退回 BIOS 文本模式。固件可能报告可用模式却无法通过检查，黑屏或系统崩溃风险仍存在。
- 映射只覆盖当前模式所需字节。GDI 使用系统管理的位图进行软件绘制。不写 GPU 命令环，不重设 GTT，不刷固件，不替换系统 VGA 驱动。设置显示模式本身会改变硬件状态。不支持多屏、热插拔、睡眠恢复、DOS 全屏、DirectDraw 硬件加速、Direct3D HAL、OpenGL ICD、视频硬解。

## 取得设备后

**先采集，再决定是否加载驱动。** 参考[独立工具说明](docs/TOOLS.txt)。在 XP 正常启动且使用原有驱动时运行 `j19probe.exe`、`j19d3d.exe`，记录实际视频接口。确有需要时，在 FreeDOS 实模式下运行 `J19VBE.COM`。如未找到匹配硬件、可用 VBE 线性模式或可恢复的测试环境，请不要强制安装。诊断程序不依赖本驱动。通用虚拟显卡无法验证真实 0F31 寄存器。

本包中的驱动未签名，也未通过微软认证。仅用于可还原的离线测试机。先保留能启动的原系统整盘镜像、原驱动和恢复介质，确认有办法在黑屏时还原系统。只接一台显示器，首次测试期间避免待机、休眠和拔插。若以后准备真机测试，使用设备管理器的“更新驱动程序”及“从磁盘安装”，选取实验目录中的 `j19.inf`。选择前核对硬件 ID，不修改 INF 绕过匹配，不将实验文件覆盖到系统 VGA 驱动。安装后先确认设备状态、默认桌面与重启，再逐项切换实测可用的模式。异常时从 F8 安全模式回滚或卸载实验驱动，无法进入系统时还原镜像。回滚并非一定成功。

## 从源码复现

以下步骤在 macOS 或 Linux 开发机执行。进入含 `build.py` 的目录。需要 Python 3、系统 C 编译器、POSIX shell 和 [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215)。本次使用 20261215 macOS universal 版，版本信息来自下载包，工具链未随项目分发。将下方路径改为工具链解压目录，目录内应有 `bin` 和 `i686-w64-mingw32/lib`。

```sh
export LLVM_MINGW=/absolute/path/to/llvm-mingw
python3 -m venv .venv
.venv/bin/python -m pip install -r requirements.txt
.venv/bin/python verify.py
```

`verify.py` 依次构建并检查 SP2 与 SP3。需要单次构建时，先执行 `XP_SP=2 .venv/bin/python build.py` 或 `XP_SP=3 .venv/bin/python build.py`，再执行 `.venv/bin/python check.py`。

`build/` 中的 j19mp.sys、j19disp.dll、j19.inf 构成一组。j19probe.exe、j19d3d.exe、j19vbe.com 是独立工具。`trace.pe` 是测试专用函数容器，不能安装或直接运行。构建脚本校验 x86 目标、子系统版本、校验和、导入库和重定位信息。驱动通过 LLVM-MinGW 的 DDK 头文件和导入库构建，未使用微软原版 XP DDK、Verifier 或 WHQL 工具做验证。GDI 编译使用的两个前置声明头只适用于未启用 DirectDraw 的构建。

`check.py` 运行 C 单元测试和 Unicorn 模拟。设置 `CC` 与 `CHECK_CFLAGS` 可为宿主 C 测试启用 ASan 和 UBSan。它们不检查 Windows 内核。测试中的 BIOS、PCI 资源、MMIO、GDI 和 D3D 接口为构造数据。`tests/test_trace.py` 读取 x86 诊断程序的绘图参数，按一种可能的格式构造 DP2，由 x86 编码器生成命令片段，最后以 CPU 参考算法回填像素。这条链用于定位格式错误，未连接 XP 真实运行库或 GPU。

## 距离原生 D3D9 还缺哪些工作

1. 先确认主板的 VBE、显示平面和实际映射。通过复位、分辨率来回切换和持续绘制测试后，再评估是否需要独立模式设置。
2. 在真机上验证电源域、内存归属、GTT、命令环、缓存同步、完成通知、超时和恢复。第一笔提交应使用独立的离屏缓冲，校验结果和边界。严禁将现有命令片段当作完整批次直接发送。
3. 完成 XP DirectDraw 与 Direct3D 回调、资源及上下文管理、能力协商、状态处理、着色器与渲染目标。按实现范围报告能力。通过三角形读回、明确的硬件完成记录、复位和目标游戏测试后，才能判断是否具备可用加速。

## 参考

- [Intel Bay Trail / Valleyview 图形编程手册](https://www.intel.com/content/www/us/en/docs/graphics-for-linux/developer-reference/1-0/bay-trail.html)，第 5、7、9、10 卷和第 2 卷指令及寄存器表。
- [Linux i915 显示基址](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/i915/display/intel_display_reg_defs.h)、[主平面寄存器](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/i915/display/i9xx_plane_regs.h)和[显示管线寄存器](https://github.com/torvalds/linux/blob/v6.16/drivers/gpu/drm/i915/i915_reg.h)用于核对地址与位域。
- 微软的 [VideoPortGetAccessRanges](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/video/nf-video-videoportgetaccessranges)、[VideoPortGetDeviceBase](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/video/nf-video-videoportgetdevicebase)、[VideoPortQueryServices](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/video/nf-video-videoportqueryservices)、[DrvEnableSurface](https://learn.microsoft.com/en-us/windows/win32/api/winddi/nf-winddi-drvenablesurface) 与 [DrvAssertMode](https://learn.microsoft.com/en-us/windows/win32/api/winddi/nf-winddi-drvassertmode)。
- 研究时参考了 [WINVBE 的 NT 驱动组织和构建方法](https://github.com/ages2001/WINVBE/tree/aca0a2c602f393c73e80c328ceea1a1f67ceda41/SRC/nt)。本包未分发 WINVBE 或 Intel 的预编译驱动。各离线模块的 README 另附具体依据。
