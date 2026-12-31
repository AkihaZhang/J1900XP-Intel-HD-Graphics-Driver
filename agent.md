# J1900XP 开发与交接指南

目标设备为 Intel J1900 的 Valleyview 核显 `PCI\VEN_8086&DEV_0F31`。同一套 XPDM 驱动面向 **Windows XP SP2 和 SP3 32 位**，最低基线为 SP2。目标是让 DirectDraw HAL 和 Direct3D 9 在 GPU 上执行游戏负载。

**接手时先分清两条路径。** 安装版通过传统 VBE 设置单屏模式，由 GDI 和 CPU 绘制。显示 DLL 内已经有 HAL 回调，但 [真实 PDEV](driver/display.c) 的 `Screen.link` 尚未绑定后端。测试夹具可以驱动编译出的 x86 回调，平台、完成记录和像素模型来自测试。尚无真实 XP、0F31 或 HP t628 的运行结果。

## 开始一项任务

1. 先读 [README](README.md)、[开发存档末尾](docs/PROGRESS.md#继续开发入口)和相关模块的 README。评估 Ivy Bridge 复用时先查[已有调查](docs/IVB-VLV.md)。不要重复已完成的二进制对照。
2. 在仓库根目录确认当前分支、已有改动和近期提交。分别检查工作区和暂存区，保留他人的工作。若从开发包解压源码，请用包内 `checks.txt` 识别提交。

   ```sh
   git status -sb
   git diff --stat
   git diff --cached --stat
   git log -5 --oneline
   ```

3. 查看[开放的 PR](https://github.com/AkihaZhang/J1900XP-Intel-HD-Graphics-Driver/pulls)，选定独立的改动范围。多人同时工作时，用独立克隆或从最新 `origin/main` 建立 worktree。各自保留独立的 `build/`，避免不同目标互相覆盖。例如在有远端的 Git 副本中执行以下命令，将分支名和目录改成自己的任务名。

   ```sh
   git fetch origin
   git worktree add -b agent/ddraw-readback ../j19-ddraw-readback origin/main
   cd ../j19-ddraw-readback
   ```

## 从干净源码复现

在 macOS 或 Linux 使用 Python 3.10 以上、宿主 C11 编译器和 [LLVM-MinGW 20261215](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215)。[CI](.github/workflows/check.yml) 列出 Linux 下载包与校验值。先把下方 `LLVM_MINGW` 改为解压目录的绝对路径，目录内应有 `bin/` 和 `i686-w64-mingw32/lib/`。无需 XP、硬件或厂商驱动包。

```sh
export LLVM_MINGW="$HOME/llvm-mingw"
test -x "$LLVM_MINGW/bin/i686-w64-mingw32-clang"
python3 -m venv .venv
. .venv/bin/activate
python -m pip install -r requirements.txt
python verify.py
```

[verify.py](verify.py) 顺序调用 [build.py](build.py) 和 [check.py](check.py)，按 SP2、SP3 宏各执行一遍，再逐字节比较 [artifacts.py](artifacts.py) 中的分发文件。当前主线包含驱动三件套、七个 XP 工具和一个 DOS 工具。不要用 `python -O` 或 `PYTHONOPTIMIZE`，测试依赖断言。

迭代时先运行 `XP_SP=2 python build.py`，再按下表选测。修改 C 代码后要重新编译，避免误测旧 PE。完整单目标回归用 `python check.py`。新增用例要接入该脚本或现有测试入口。

| 任务 | 从哪里读 | 构建后先跑 |
|---|---|---|
| XPDM 启动、模式与回滚 | [mini.c](driver/mini.c)、[display.c](driver/display.c)、[兼容基线](compat/README.md) | `python tests/test_driver.py`、`python compat/check_xp.py` |
| DirectDraw 表面、色键、缩放和读回 | [HAL](hal/README.md)、[表面](ddraw/j19_dd.c)、[交换](hal/j19_exchange.c) | `python tests/test_ddraw.py`、`python tests/test_stretch.py`、`python tests/test_exchange.py` |
| D3D9 回调、资源与事件 | [j19_d3d.c](hal/j19_d3d.c)、[DP2](dp2/README.md) | `python tests/test_d3dhal.py`、`python tests/test_buffers.py`、`python tests/test_query.py` |
| 着色器、纹理与深度 | [顶点](gen7draw/README.md)、[管线与 EU](gen7pipe/README.md)、[诊断程序](d3dtest/README.md) | `python tests/test_shader.py`、`python tests/test_texture_app.py`、`python tests/test_depth_app.py` |
| 内存、双引擎、异常停止 | [平台契约](hal/j19_owner.h)、[GGTT](gtt/README.md)、[BLT](gen7/README.md)、[提交与完成](engine/README.md) | `python tests/test_owner.py`，再用 `python check.py` 覆盖宿主 C 测试 |
| 设备清单与固件初筛 | [t628 清单](docs/HP-t628.md)、[XP 探针](probe/README.md)、[DOS 查询](vbecheck/README.md) | `python preflight/test_preflight.py`、`python vbecheck/test_vbe.py` |

可选交叉检查可按改动范围启用，常规构建无需这些额外工具。

- 宿主测试可用 `CC=clang CHECK_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" python check.py`。这只检测宿主 C 代码。
- 设置 `J19_GENXML` 指向 Mesa 22.3.6 的 `src/intel/genxml/gen7.xml`，在回归时独立解码渲染批次。设置 `J19_MESA_TOOLS` 指向含 `i965_asm` 和 `i965_disasm` 的目录，可增加着色器指令对照。运行 `python gen7pipe/eu/assemble.py "$J19_MESA_TOOLS"` 核对汇编源和生成头。改动汇编后才用 `--write` 重新生成并检查差异。

## 开发边界

- **XP 兼容性**　内核路径保持 freestanding C、整数指令和有界栈帧。保留 [ABI 检查](hal/abi.c)、[内核检查](compat/kernel.py)和 SP2/SP3 导入及转发检查。新增依赖时核对两个原始系统的导出，包含动态解析的函数。不要引入 CRT、D3DX 或仅 SP3 可用的依赖。
- **设备所有权**　沿 [j19_owner_prepare 和 j19_owner_connect](hal/j19_owner.c) 追到 [j19_window.c](engine/j19_window.c)。[tests/owner.c](tests/owner.c) 提供模拟平台，[submit/](submit/README.md) 是离线队列模型。不要把测试平台、伪造的完成记录或用户提供的物理地址、批次接到安装版。
- **提交与恢复**　先验证资源身份、范围、代次、页表、两域唤醒和命令环状态，再发布 TAIL。提交结果不明或超时后停止新工作。确认 DMA 停止、映射已撤销后才可复用内存。没有确认归属的 MMIO 和硬件状态页不得试写。
- **证据**　报告中分开记录源码检查、宿主模型、x86 模拟和真机结果。INF 匹配、桌面显示、HAL 创建成功、模拟像素正确都不足以证明硬件加速。实机验收需要目标设备上的作业完成、像素与边界核对、失败恢复和实际游戏结果。

## 提交和交接

1. 每次 PR 聚焦一项可验证的变化。给新增行为补正常与失败用例。保持 `driver/j19.inf` 的 CRLF。不要提交工具链、厂商二进制、个人报告、内存转储、`build/` 或 `outputs/` 产物。
2. 代码改动在提交前跑 `python verify.py`，记录成功、失败或缺失的环境。只改文档时检查相对链接、命令和状态描述。执行 `git diff --check`，按文件暂存后再核对 `git diff --cached` 和 `git diff --cached --check`。
3. 协作 Agent 通过分支向 `main` 提交 PR，留给独立审阅者复核差异、测试和 CI。按 [PR 模板](.github/pull_request_template.md) 说明验证范围。里程碑更新 [开发存档](docs/PROGRESS.md)，写下剩余阻塞和下一项可复现的检查。
4. 打包是独立步骤。`python package.py` 从 Git HEAD 导出已提交源码并重跑验证，会覆盖 `outputs/` 内同版本 ZIP。复核时使用干净的独立克隆。只有正式准备新版本时才同步修改版本、INF、工具清单和发行说明。
