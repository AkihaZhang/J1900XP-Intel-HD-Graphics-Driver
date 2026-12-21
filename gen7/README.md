# Valleyview Gen7 二维命令编码器

此模块生成两种 BLT 指令的 32 位字序列，仅供离线测试和后续驱动内部集成。**没有向 GPU 提交命令，尚无硬件加速。** 不提供用户态提交接口，不操作寄存器、GTT、环形命令缓冲区或显示输出，也不实现 Direct3D。

## 离线验证

在本目录运行下列命令，宿主机无需 Windows、J1900 或网络。

```sh
cc -std=c99 -O2 -Wall -Wextra -Werror j19_blt.c test_blt.c -o test_blt
./test_blt
```

测试核对 1920×1080 示例的全部指令字、右下角单像素、零尺寸、地址与坐标溢出、缓冲区不足、过小映射、格式及对齐等情况。在 5×4 像素、每行 64 字节的表面上穷举 150 次填充及 1650 次复制。测试按指令字段还原绘制过程，与操作前的像素副本逐项比对，覆盖四个方向的重叠和行尾填充字节。CPU 模型不能验证 GPU 的缓存一致性、时序或真机行为。

可单独检查无 CRT 的 Windows x86 目标文件。测试程序不应链接进内核。

```sh
clang -target i686-pc-windows-msvc -std=c89 -O2 -ffreestanding \
  -fno-stack-protector -mno-sse -mno-sse2 -Wall -Wextra -Werror \
  -c j19_blt.c -o j19_blt.obj
llvm-nm --undefined-only j19_blt.obj
```

## 输入和使用范围

- 只接受驱动拥有并固定的线性 XRGB8888 或 RGB565 表面。调用者从受信的显存管理器取得 GTT 大小、GPU 虚拟基址和整段映射的长度，并确保页表、所有权和可访问性在执行期间有效。不能将 PCI BAR、VBE 返回的物理地址或用户指针直接填入。编码器只能做数值检查。
- 此版本要求 4 KiB 对齐的映射边界及 GTT 上限，将可用 GPU 地址范围限制在 2 GiB 内。仅支持正的有符号 16 位行距，且必须是 64 字节的倍数。矩形左上角计入、右下角排除，宽高以像素为单位。行距和映射长度以字节为单位。
- `j19_blt_fill` 用原生像素值覆盖 16 或 32 位像素，输出 6 个 DWORD。`j19_blt_copy` 在同一表面内按相同尺寸复制，输出 8 个 DWORD。`j19_blt_transfer` 支持不同基址和行距的同格式表面，拒绝映射区间交叠。输出区必须是驱动私有且与表面描述无交叠的独立暂存区。返回 0 意味着拒绝操作，输出区不变，调用者应回退到软件绘制并丢弃旧内容。
- 此处仅产生单条指令。接入前仍需实现引擎初始化、内存隔离、提交、同步、超时与恢复。首次真机验证应在离屏缓冲区比对结果及边界哨兵，再考虑接入桌面。

## 参考资料

- Intel [Valleyview PRM 第 2b 卷，页 574–575、626–628](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=574) 列出 XY_COLOR_BLT 和 XY_SRC_COPY_BLT 的命令长度、字节掩码、坐标、基址及字段布局。
- Intel [第 9 卷，页 5、7、12、30–33](https://cdrdv2-public.intel.com/690892/intel-os-gfx-prm-vol9-blitter.pdf#page=30) 说明 ROP、重叠复制和线性行距。第 2b 卷的行距栏标题容易造成误解，第 9 卷第 31 页明确区分两种单位，线性表面使用字节，分块表面使用 DWORD。此处编码线性行距，1920 像素紧排行距写入 7680。
- Intel [第 2d 卷，页 34、39](https://cdrdv2-public.intel.com/690878/intel-os-gfx-prm-vol2-cmd-ref-structures.pdf#page=34) 分别说明线性目标和源的行距单位。颜色深度和写入掩码以第 2b 卷对应的具体指令为准。
- Intel [第 5 卷，页 27–28](https://cdrdv2-public.intel.com/690888/intel-os-gfx-prm-vol5-memory-views.pdf#page=27) 说明全局 GTT 地址转换及容量。实际可用区间需由驱动进一步限制。
