# XP SP2 兼容基线

本项目将 XP SP2 x86 作为最低目标。SP2 与 SP3 分别编译并比较十个交付文件，另外在开发机上检查 **实际 PE 导入表、显式动态入口和系统转发链**。这两种检查不能替代安装、启动和实机运行。

## 样本

使用独立的英文 x86 服务包，核对原包摘要后静态解包。只读取文件，未执行安装程序。SP2 来自[历史归档](https://archive.org/details/XP-SPs_Enu_EXE)，原包 SHA-1 与[历史校验记录](https://learn.microsoft.com/en-us/answers/questions/2512291/downloading-the-elusive-service-pack-2-for-windows)一致。SP3 使用 Microsoft Update Catalog 下载服务器的[独立包](https://catalog.s.download.windowsupdate.com/msdownload/update/software/dflt/2008/04/windowsxp-kb936929-sp3-x86-enu_c81472f7eeea2eca421e116cd4c03e2300ebfde4.exe)。以下 SHA-256 是本次核对样本的标识，不是发行商签名验证。

| 样本 | 内核版本 | 实测 SHA-256 |
|---|---|---|
| KB835935 SP2 ENU | 5.1.2600.2180 | `8e4c617eb3b8c61f5d8011aa0e692829a5166bd73e9064e5d318f4579dcc8dfa` |
| KB936929 SP3 ENU | 5.1.2600.5512 | `62e524a552db9f6fd22d469010ea4d7e28ee06fa615a1c34362129f808916654` |

## 结果和边界

| PE 文件 | 按文件去重的依赖项数 | SP2 | SP3 |
|---|---:|---|---|
| j19mp.sys | 11 | 匹配 | 匹配 |
| j19disp.dll | 10 | 匹配 | 匹配 |
| j19probe.exe | 37 | 匹配 | 匹配 |
| j19dd7.exe | 22 | 匹配 | 匹配 |
| j19d3d.exe | 23 | 匹配 | 匹配 |
| j19scene.exe | 23 | 匹配 | 匹配 |
| j19shader.exe | 23 | 匹配 | 匹配 |
| j19depth.exe | 23 | 匹配 | 匹配 |

文件间同一个 API 会分别计数。两套系统核对了 videoprt.sys、win32k.sys、Win32 库和三种按名称获取的依赖，包括 GetNativeSystemInfo、DirectDrawCreateEx、Direct3DCreate9。对 Wine 的负向探测无需 Windows 提供该符号。已追踪 VideoPortReadRegisterUlong 和 VideoPortZeroMemory 到 NTOSKRNL，以及 GetLastError 到 NTDLL。NTOSKRNL 也检查了 NTKRNLMP。使用系统 DirectX 9.0c 核心，不依赖 D3DX、额外 CRT 或 DX10。[微软的 DirectX 运行库说明](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/directx-setup-for-game-developers#directx-runtime)

另外核对了 [Ivy Bridge XP 5437](../docs/IVB-VLV.md) 的 igxpmp32.sys、igxprd32.dll、igxpgd32.dll、igxpdv32.dll、igxpdx32.dll、igxpco32.dll，静态依赖分别为 170、25、59、29、30、114 项，均在这两套样本中解析成功。HAL 也核对了 HALMACPI。此结果只涵盖这六个模块的静态依赖和转发关系，不涵盖安装器、媒体组件、运行时按名称加载的私有模块和未公开协议。仓库不包含任何微软、Intel 原始二进制。

[导出快照](xp-exports.json)只记录项目所用名称、直接转发、版本和文件摘要。默认检查会拒绝未纳入快照的直接依赖。新增 GetProcAddress 需同步更新显式依赖清单。缺失、错版、符号不存在、转发闭环都需要解决。导出表不校验 DDI 参数布局、内核调用时机、COM/WMI 注册、厂商私有 ABI、驱动签名、实际加载或硬件行为。

## 内核栈与指令检查

构建时用 Clang 生成各编译单元的栈报告。`compat/kernel.py` 拒绝动态栈帧以及超过 1536 字节的单个静态栈帧，并对最终 SYS 和 DLL 中整个可执行区逐条反汇编、核对原字节。只允许已审核的 x86 整数与字符串指令。GPU 的 EU 机器码存储在数据区，CPU 不执行这些字节。

`tests/test_driver.py` 给 x86 回调测试分配 4 KiB 栈，包含参数和返回地址，紧邻的下一页不映射。这个测试预算只涉及执行过的路径。静态帧报告不合计嵌套调用和系统回调开销，两种检查都不能证明真实 XP 内核有多少可用栈空间。

## 离线复现

先在仓库根目录构建。默认运行 `python3 compat/check_xp.py` 即可核对快照，无需厂商包。若持有原始服务包，将 i386 目录中的压缩文件分别展开为原文件名，每个 SP 一个扁平目录，包含快照列出的文件。NTDLL 取自 i386 根目录。可选的 Intel 对照还需要 hal.dll、halmacpi.dll、shlwapi.dll、shell32.dll、version.dll、newdev.dll 等。不要使用 update 或系统升级目录的同名副本。

```sh
python3 compat/check_xp.py --sp2 /path/to/SP2 --sp3 /path/to/SP3 --write build/xp-exports.json
cmp build/xp-exports.json compat/xp-exports.json
python3 compat/check_xp.py --sp2 /path/to/SP2 --sp3 /path/to/SP3 --intel /path/to/5437/Graphics
```

内核版只编译 `j19_dp2_plan` 入口。它对当前上下文只读，使用随适配器分配的独立工作区完成两遍解码，提交准备成功后才更新原始状态。工作区不能和当前上下文共用。宿主工具仍可使用原有接口。加入像素常量后的 x86 对照构建中，切换工作区使显示 DLL 最大静态帧从 1088 字节降到 680 字节。这个数字随代码和编译器变化。
