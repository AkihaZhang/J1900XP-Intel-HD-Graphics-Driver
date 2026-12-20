# J19Probe 硬件报告

在 J1900 机器的本地 XP 桌面上，把 `j19probe.exe` 放进可写、路径较短的文件夹并双击。运行时保持目标显示器连接。成功后会弹窗，报告保存在程序旁边的 `j19probe.txt`，可用记事本打开。重名时自动改用 `j19probe-001.txt` 至 `j19probe-999.txt`，不会覆盖已有文件。完整报告的末行是 `[End of report]`。

程序只读查询本机的 SetupAPI、显示设置、注册表和 WMI，只新建报告。它不会安装驱动、切换分辨率、访问显卡寄存器或上传数据。报告省略序列号字段、设备实例路径、账户信息和原始 EDID。请在分享前检查厂商填入的主板型号等文本。可以另外说明实际使用的是 HDMI、VGA 还是其他接口，以及目标分辨率和刷新率。

- `Hardware ID` 含 PCI 厂商、设备、子系统及修订号，以系统提供的字段为限。即使没有显示驱动，也会按 PCI 类别查找设备。
- `Current` 和 `Available modes` 反映 Windows 当前能看到的模式。它们不能证明固件支持哪些 VBE 模式，也不能证明存在 GPU 加速。
- `Cached EDID` 只解读通过校验的基础块第一个详细时序。该值可能来自旧缓存，也可能与当前模式不同。多屏时，各节的编号彼此独立。
- 如果精简 XP 缺少 WMI、系统没有记录 EDID 或驱动没有完整注册信息，部分字段可能显示 `unavailable`。工具面向 XP SP2/SP3 x86，仍需在实机验证。

## 构建和解析器测试

在本目录使用 LLVM-MinGW 交叉编译，不依赖 C 运行库。请将工具链的 `bin` 目录加入 PATH。

```sh
i686-w64-mingw32-clang -std=c11 -Os -ffreestanding -fno-stack-protector -nostdlib -Wall -Wextra -Werror -s -Wl,--no-insert-timestamp,--entry,_start,--subsystem,windows:5.01 -o j19probe.exe j19probe.c -lkernel32 -luser32 -lsetupapi -ladvapi32 -lole32 -loleaut32 -lwbemuuid
llvm-readobj --file-headers --coff-imports j19probe.exe
```

在开发机运行合成 PCI ID 和 EDID 测试，覆盖缺失字段、损坏数据、逐行与隔行时序。测试不会调用 Win32 API。

```sh
cc -std=c11 -Wall -Wextra -Werror test_parser.c -o test_parser
./test_parser
```
