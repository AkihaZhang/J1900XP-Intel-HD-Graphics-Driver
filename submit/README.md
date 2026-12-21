# Valleyview BLT 环形队列离线模型

本模块把驱动内部的填充或同表面复制请求编码成 BLT 指令，附加完成标记，并放入 CPU 内存中的模拟队列。`j19_submit_step` 在调用者提供的 CPU 暂存图上模拟一项操作。没有 GPU 提交、MMIO、DMA、页表修改、中断或硬件复位。测试结果只能验证模型与编码。

## 构建和验证

在本目录运行以下命令。只需支持 C11 的宿主编译器。

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror j19_submit.c ../gen7/j19_blt.c test_submit.c -o test_submit
./test_submit
```

测试逐字核对 BLT 与完成指令，检查队满、错误的地址和长度、故障锁定、时间计数回绕、恢复后旧标记失效及序号耗尽。混合测试在有行尾填充的图像上执行 20,000 次模拟绘制，以独立的操作前图像副本逐像素比对，覆盖 224 次环形回绕。

## 调用约定

1. 为单个会话分配独占的 `j19_queue`。结构体大于 4 KiB，勿置于驱动小栈上。串行调用，队列、完成标记和 CPU 图像的内存区域必须互不重叠。调用者必须保证图像地址可读写、正确对齐、长度真实，且在同一队列使用期间始终指向同一图像。
2. 用 `j19_submit_init` 初始化一次。使用 `../gen7/j19_blt.h` 定义的线性 XRGB8888 表面。为环和状态分别预留一页虚构的 GPU 地址，不能与图像或彼此重叠。不得传入用户态指针、真实显存或硬件队列。
3. 只使用 `j19_submit_fill` 或 `j19_submit_copy` 入队，接收 `{seq, epoch}`。没有原始指令提交入口。队列满时返回 `J19_Q_FULL`，指令和输出标记保持原样。序号到达上限时返回 `J19_Q_LIMIT`，可先排空再执行恢复。
4. `j19_submit_poll` 只查询标记。未完成时返回 `J19_Q_PENDING`，完成返回 `J19_Q_OK`。标记仅在所属会话和代次内有效。`j19_submit_step` 检查编码、地址和顺序，执行成功才推进已完成序号，空队列返回 `J19_Q_IDLE`。格式检查无法发现所有仍合法的参数变化，队列始终由受信代码独占。
5. 输入同一个单调毫秒时钟的低 32 位。待处理期间，相邻检查间隔应小于 2³¹ 毫秒。首项入队启动计时，成功完成工作重置计时，追加请求不会延期。超时在下一次调用时检测，返回 `J19_Q_TIMEOUT`。检测到命令或队列结构错误时返回 `J19_Q_CORRUPT`。两者均锁定队列，直至显式恢复。
6. `j19_submit_recover` 丢弃所有排队项并增加代次，旧标记返回 `J19_Q_STALE`。已写图像不会回滚。代次耗尽时销毁会话并丢弃全部旧标记。若配置自身已损坏，恢复会被拒绝。

## 指令依据

- Intel [Valleyview PRM 第 2b 卷，第 462–464、474 页](https://cdrdv2-public.intel.com/690874/intel-os-gfx-prm-vol2-cmd-ref-instructions.pdf#page=462) 给出 BlitterCS 的 `MI_FLUSH_DW` 与 `MI_NOOP`。每项末尾的 4 个 DWORD 依次为 `0x13004002`、状态页 GPU 地址与 `4` 按位或、序号、代次。这里选择 GGTT 和立即数 QWord 写回，固定页首使地址按 8 字节对齐且第 5 位为零，规避手册指出的 QWord 写入问题。
- Intel [第 2c 卷，第 277–280 页](https://cdrdv2-public.intel.com/690877/intel-os-gfx-prm-vol2-cmd-ref-registers.pdf#page=277) 说明环起始地址与指针限制。队列使用 1024 个 DWORD，起址 4 KiB 对齐且高三位为零。模型用 DWORD 下标记录位置，尾指针始终对齐到 QWord。尾部放不下完整操作时用全零空指令补齐并从开头继续。此模型额外保留 64 字节空位，避免覆盖未完成项。
- [第 6 卷的命令流说明](https://cdrdv2-public.intel.com/690889/intel-os-gfx-prm-vol6-command-stream-programming.pdf) 描述硬件命令读取流程。该模型没有模拟真实预取、缓存一致性、并发、总线延迟或完成写回的可见性。不可直接把软件进度字段用作硬件完成依据。
