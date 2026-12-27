# J19D3D · Windows XP SP2 / SP3 32 位图形验证

从本机桌面打开命令提示符，切换到程序所在的可写目录，分别运行 `j19d3d.exe`、`j19scene.exe`、`j19depth.exe`、`j19shader.exe` 和 `j19tex.exe`。各自写入同名 TXT。以第一个程序为例，程序在当前目录新建 `j19d3d.txt`（重名时使用 `j19d3d-001.txt` 至 `j19d3d-999.txt`）并同步输出到控制台。命令行可用 `echo %ERRORLEVEL%` 查看退出码。全程使用隐藏窗口和离屏画面，无需肉眼判断。

XP SP2 已随系统提供 DirectX 9.0c 核心组件。这个检测器只调用核心 Direct3D 9 接口，无需额外的 D3DX 运行库。要成功创建设备，仍需显卡驱动提供对应的 HAL。[微软 DirectX 运行库说明](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/directx-setup-for-game-developers#directx-runtime)

报告的 `XP_SP2_OR_SP3_X86=1` 表示系统自报为 NT 工作站 5.1（内部版本 2600），服务包为 SP2 或 SP3，且 [GetNativeSystemInfo](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/nf-sysinfoapi-getnativesysteminfo) 返回原生 x86。其他系统即使读回正确图像也不计为候选通过。请关闭应用兼容模式以减少版本误报。

程序从系统目录加载 Direct3D 9，依次测试各适配器。每次只申请 HAL 和硬件顶点处理，检查返回的设备类型、适配器序号和顶点处理模式。没有 REF、SW、混合或软件顶点处理回退。`HWVP_only` 表示设备报告仅用硬件顶点处理，独立的 `PUREDEVICE` 优化标志没有申请。[微软顶点处理说明](https://learn.microsoft.com/en-us/windows/win32/direct3d9/processing-vertex-data)

`j19d3d` 采用未预变换 XYZ 顶点，在 64×64、无多重采样的 A8R8G8B8 紫红色背景上绘制绿色三角形。程序[读回渲染目标](https://learn.microsoft.com/en-us/windows/win32/api/d3d9/nf-d3d9-idirect3ddevice9-getrendertargetdata)，按实际行跨度逐一检查内部和外部各 4 个 RGB 样点。报告保留调用名和十六进制 HRESULT。

`j19scene` 通过顶点和索引缓冲提交两个三角形，使用 2×2 纹理和顶点颜色调制，采样四个区域及背景共 12 个像素。

`j19depth` 创建单采样 D16 和独立的颜色表面，先清屏，再用 XYZRHW 顶点绘制六层重叠矩形。绿色区域应遮住较远的蓝色。Alpha 为 127 的黄色层应完全消失，128 的青色层应通过但不写入深度，随后白色仍能盖住交叠区。裁剪范围外应保留底色。程序只读回颜色，按实际行距检查全部 4096 个 ARGB 值并报告首个出错坐标。屏幕坐标顶点本身不能证明硬件执行了顶点变换。

`j19shader` 请求至少支持 vs_2_0 和 ps_2_0 的 HAL。它创建顶点声明和两段内置的 D3D 字节码。通过两次绘制改变独立的顶点矩阵和像素颜色常量，让相同的紫红色顶点分别生成左红和右蓝两个矩形。每个矩形宽 24、高 48，背景为 0xFF112233。读回全部 4096 个 ARGB，首个错误会记录坐标和数值。若驱动没有报告着色器能力，程序会明确跳过绘制并记录原因。

`j19tex` 把 16 种 ARGB 组合写到 4×4 系统纹理，通过 [UpdateTexture](https://learn.microsoft.com/en-us/windows/win32/api/d3d9/nf-d3d9-idirect3ddevice9-updatetexture) 上传到默认池。用 `vs_2_0` 传递位置、颜色和纹理坐标，`ps_2_0` 执行点采样、DP3、MAD_SAT 和 LRP。按 [D3D9 的像素中心约定](https://learn.microsoft.com/en-us/windows/win32/direct3d9/directly-mapping-texels-to-pixels) 把边界放在 7.5 和 55.5，每个纹素应覆盖 12×12 个像素。逐一检查 2304 个着色结果和 1792 个背景像素，包括 Alpha。

[纹理回放](../tests/test_texture_app.py)使用带额外行距的输入与读回表面，检查上传、清屏、绘制和复制的顺序。独立数值表用于核对像素和行末填充。测试还注入单个颜色或 Alpha 错误、异常行距及 API 失败，确认程序能拒绝错误结果。

[着色器联调](../tests/test_shader_app.py)从 x86 EXE 捕获声明、程序、常量和顶点，经模拟运行库组装为 DP2。读取 x86 HAL 写入模拟命令环的批次，按 GGTT 找到状态和顶点。独立 CPU 模型完成顶点变换、像素运算、光栅化和复制，最后把读回图像交给 EXE 核对。尚未在 XP 实际运行库或 Valleyview GPU 运行。

[场景测试](../tests/test_scene.py)和[深度测试](../tests/test_depth_app.py)通过模拟 Win32 调用、手工构造的 DP2 转换和离线像素模型复核 x86 二进制。后者还独立检查每个模拟 D16 样本。真实的 XP 运行库、硬件执行与回读仍需实测。

| 退出码 | 含义 |
|---|---|
| 0 | 匹配 XP SP2 或 SP3 32 位，至少一个自报为 8086:0F31 的适配器通过，未命中可疑特征 |
| 1 | 找到目标 ID 且有测试失败，没有取得 0 的结果 |
| 2 | 仅检测到其他设备，或身份不可识别，或绘制通过但系统不匹配或有可疑特征 |
| 3 | 运行环境初始化、枚举或报告写入失败 |

**退出码 0 仅说明这条绘制路径通过。** 检查项包括系统版本、运行库路径、远程会话、Wine、部分软件或虚拟设备名称和硬件能力标志。包装器能模拟 HAL 和 PCI ID，硬件执行仍需结合驱动提交及 GPU 完成记录核实。测试未覆盖游戏、完整着色器能力、视频解码和屏幕呈现。

报告不记录用户名、主机名、设备 GUID 和完整路径。适配器描述与驱动名来自本机驱动，分享前可自行检查。

## 单独构建

在本目录使用 LLVM-MinGW 的 32 位工具链，无需链接 CRT 或 D3DX。其余程序替换下面命令中的源文件名和输出文件名即可。

```sh
i686-w64-mingw32-clang -std=c11 -Os -Wall -Wextra -Werror \
  -ffreestanding -fno-stack-protector -nostdlib -Wl,--entry,_start \
  -Wl,--subsystem,console:5.01 -Wl,--major-os-version,5,--minor-os-version,1 \
  j19d3d.c -o j19d3d.exe -luser32 -lkernel32
```
