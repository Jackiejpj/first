# xv6 期末任务 1

这是在 Ubuntu 24.04 的实验源码上集成的 RISC-V xv6。默认配置启动 4 个 CPU，启用 2 MiB 超级页，并预留 16 个超级页。功能与验收步骤见 [期末验收清单](docs/CHECKLIST.md)。

## 构建与启动

在源码目录运行以下命令。虚拟机已有 GNU Make、RISC-V GCC/binutils、QEMU、Perl、bc、Python 3 和 pexpect。其他 Ubuntu 24.04 机器可用下列软件包配置环境。

```bash
sudo apt install build-essential gcc-riscv64-linux-gnu binutils-riscv64-linux-gnu \
  qemu-system-misc perl bc python3 python3-pexpect
make -j4
make qemu
```

看到 xv6 的 `$` 提示符后可运行清单里的来宾命令。按 Ctrl+A，再按 X 退出 QEMU。`make qemu` 使用临时写入层，`make qemu-fs` 将改动保存到当前 `fs.img`。文件系统格式在本次扩展中更新，应使用本项目构建的新镜像。

## 配置和自动验收

```bash
make test-final
make test-final SUPERPAGES=0 CPUS=4
make test-final SUPERPAGES=1 SUPERPAGE_COUNT=1 CPUS=4
make test-final CPUS=1
make test-final ATTACK=1
make test-full-fs
```

`conf/lab.mk` 定义默认值。`SUPERPAGE_COUNT` 可设为 1 至 32，计数覆盖用户超级页池。`SUPERPAGES=0` 关闭内核和用户超级页。变更任何配置都会触发重编译。完整大文件测试使用单核来宾，顺序写入并读回 65,803 个 1 KiB 块，运行时间以分钟计。

`ATTACK=1` 用于演示 System calls 实验的 “Attack xv6”：内核释放页时不再填充垃圾，`sbrk()` 分配的页也不清零，`secret` 留下的内容因此能被 `attack` 读回。默认 `ATTACK=0` 的内核会清理这些页，攻击必然失败，这是安全的正常状态。演示步骤：`make qemu ATTACK=1`，再在来宾中运行 `secret abc12345`，然后运行 `attack`，应打印 `abc12345`。

## 课程官方评分脚本

各实验的 `grade-lab-*` 脚本可以复制到本目录运行。需要说明的差异：

- 官方要求的 `answers-*.txt` 和 `time.txt` 不在本项目范围内，相应条目会失分。
- `attack` 测试需要 `ATTACK=1` 构建，例如 `ATTACK=1 ./grade-lab-syscall`（评分脚本内部调用 make，用环境变量传入配置）。
- `bigfile` 在 4 核下写入并读回 65,803 块需要 6–8 分钟，超出 `grade-lab-fs` 的 240 秒上限。原 fs 实验内核在本虚拟机上 4 核同样需要约 400 秒。完整大文件请用 `make test-full-fs` 验收。
- Traps 实验要求在 `sys_pause` 中调用 `backtrace()`。本项目改为提供 `backtrace` 系统调用，`bttest` 直接调用它，输出仍是官方评分要求的 3 帧（sysproc.c、syscall.c、trap.c）。这样其他程序每次 `pause()` 时不会输出调用栈。

## 测试程序的调整

为了与 COW、超级页和多核共存，以下课程测试做了改动，原因如下：

- `pgtbltest`：COW 之后子进程的页是只读 COW 页，检查条件允许 `PTE_COW` 代替 `PTE_W`；新增 pgaccess、单超级页 COW 拆分和 `SUPERPAGES=0` 检查。
- `kalloctest`：只用 4 KiB 页的 `sbrk`（`SBRK_4K`），否则大块 `sbrk` 会先占用超级页池，原版 test2 会误报 “losing pages”。test3 保留 256 页余量，因为 COW 下 fork 后的第一次栈写入也需要新页，内存完全耗尽时内核按 COW 实验要求杀死进程，而原版测试默认 fork 只会干净地失败。
- `usertests writebig`：常规回归只写到跨过二级间接块边界，完整上限交给 `bigfile`。
- 内核中的 `rwlktest` 支撑代码：按到达顺序分配角色，测试结束时重置屏障，可在同一次开机中重复运行。步骤信息改在进入屏障前打印，消除原版中写者因串口输出变慢而被读者抢先的偶发误报。

## 目录结构

| 目录或文件 | 内容 |
|---|---|
| `kernel/` | Trap、系统调用、内存分配、页表、调度、同步与文件系统 |
| `user/` | Shell、管理工具、各实验和回归测试 |
| `mkfs/` | 文件系统镜像生成器 |
| `conf/lab.mk` | 集成配置及 CPU 与超级页默认值 |
| `tests/run_final.py` | 启动 QEMU 并核对来宾输出 |
| `docs/CHECKLIST.md` | 按任务编号排列的验收清单 |
| `results/` | Ubuntu 虚拟机上的 QEMU 测试日志 |

## 来源与集成决策

- `Desktop/xv6-labs-2025-proc-verified` 提供基线，含 trace、sysinfo、interpose、Trap、读写锁、每核页分配器和多级反馈队列。
- `xv6-pgtbl-work` 提供页表树、页表项查询、访问位、共享 PID 页和超级页映射。`Desktop/xv6-labs-2025-cow` 提供 COW 实现与回归用例。集成后普通页走每核空闲链表，超级页有独立池，二者共用物理页引用计数。
- `Desktop/xv6-labs-2025-fs` 提供二级间接块和课程版符号链接。符号链接等新系统调用统一分配编号 31–36，trace 和 sandbox 使用 64 位掩码。
- `oscheck`、`sysstat` 和 `vmmeta` 提供可直接现场运行的验收入口。`oscheck` 覆盖时钟中断（`pause`/`uptime` 与 `sigalarm` 回调）、进程管理（fork/wait、exec 传参、kill 阻塞进程）、管道 IPC（内容、EOF、超出管道缓冲区的流控）、同步与互斥（管道屏障、基于 `link()` 的互斥锁保护共享计数器）以及目录和文件元数据。Linux Rust 用户态实验和 Linux 内核模块属于 Ubuntu 实验环境，xv6 的对应能力由本项目内的 RISC-V 代码提供。
