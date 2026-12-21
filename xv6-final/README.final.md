# xv6 期末任务 1、2、3 与 mmap（合并版）

本目录是三份代码的合并结果：集成基线（任务 1，含任务 4 mmap）+ 任务 2（Tulip 网卡与 UDP）+ 任务 3（调度类）。虚拟机目录 `~/xv6-final-merged`，本机目录 `D:\xv6\workspace\xv6-final-merged`。

这是在 Ubuntu 24.04 的实验源码上集成的 RISC-V xv6。默认配置启动 4 个 CPU，启用 2 MiB 超级页，并预留 16 个超级页。功能与验收步骤见 [期末验收清单](docs/CHECKLIST.md)。

## 构建与启动

任务 5 的 Rust 内存组件需要先执行 `rustup target add riscv64gc-unknown-none-elf`。详见 [Rust 内存管理与测试](docs/task5-rust.md)。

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
make test-final MLFQ=1       # 任务 1 第 ⑧ 项：多核 MLFQ（schedtest/starvetest）
make test-net                # 任务 2：Tulip 网卡 + UDP 端到端
```

`conf/lab.mk` 定义默认值（含 `MLFQ ?= 0`：默认使用任务 3 的调度类，`MLFQ=1` 切回原多核 MLFQ）。`SUPERPAGE_COUNT` 可设为 1 至 32，计数覆盖用户超级页池。`SUPERPAGES=0` 关闭内核和用户超级页。变更任何配置都会触发重编译。完整大文件测试使用单核来宾，顺序写入并读回 65,803 个 1 KiB 块，运行时间以分钟计。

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
| `tests/run_net.py` | 任务 2 端到端测试：`make qemu-net` + `udpcheck` + `udp_host.py` |
| `kernel/tulip.c`、`kernel/net.c`、`kernel/net.h` | 任务 2：Tulip 驱动与 ARP/UDP |
| `kernel/schedclass.c` | 任务 3：调度类（实时/普通/空闲） |
| `docs/CHECKLIST.md` | 按任务编号排列的验收清单 |
| `results/` | Ubuntu 虚拟机上的 QEMU 测试日志 |

## 来源与集成决策

- `Desktop/xv6-labs-2025-proc-verified` 提供基线，含 trace、sysinfo、interpose、Trap、读写锁、每核页分配器和多级反馈队列。
- `xv6-pgtbl-work` 提供页表树、页表项查询、访问位、共享 PID 页和超级页映射。`Desktop/xv6-labs-2025-cow` 提供 COW 实现与回归用例。集成后普通页走每核空闲链表，超级页有独立池，二者共用物理页引用计数。
- `Desktop/xv6-labs-2025-fs` 提供二级间接块和课程版符号链接。符号链接等新系统调用统一分配编号 31–36，trace 和 sandbox 使用 64 位掩码。
- `oscheck`、`sysstat` 和 `vmmeta` 提供可直接现场运行的验收入口。`oscheck` 覆盖时钟中断（`pause`/`uptime` 与 `sigalarm` 回调）、进程管理（fork/wait、exec 传参、kill 阻塞进程）、管道 IPC（内容、EOF、超出管道缓冲区的流控）、同步与互斥（管道屏障、基于 `link()` 的互斥锁保护共享计数器）以及目录和文件元数据。Linux Rust 用户态实验和 Linux 内核模块属于 Ubuntu 实验环境，xv6 的对应能力由本项目内的 RISC-V 代码提供。

## 任务 3 调度类

默认构建启用 `kernel/schedclass.c`。所有 CPU 共用一个 FIFO 就绪队列，选择时跳过绑定到其他 CPU 的任务。队列最多容纳 NPROC 个进程，线性扫描便于核对顺序，但共享锁会限制多核扩展性。调度器先取出进程，再释放队列锁、获取进程锁。让出 CPU 的进程完成上下文切换后才重新入队。

| 调度类 | 选择和抢占规则 |
|---|---|
| `rt_sched_class` | 先选实时进程，0 级最高，3 级最低。同级按 FIFO 轮转，每片 3 个 tick。出现更高优先级任务时，在下一次调度或时钟中断抢占，无需等时间片结束。 |
| `fair_sched_class` | 简化 CFS，每个 tick 重选虚拟运行时间最少的普通进程。同值按入队顺序选择。0 至 3 级每 tick 分别增加 1、2、4、8，持续竞争同一 CPU 时目标份额比为 8∶4∶2∶1。新建和唤醒任务入队时对齐到当前虚拟时间下界，避免睡眠积累过多优势。 |
| `idle_sched_class` | 每核一个内核空闲任务，复用调度器栈，不占用户进程槽。没有符合绑核条件的就绪任务时执行 `wfi`，中断后重新选择。 |

用户程序包含 `kernel/types.h`、`kernel/schedinfo.h` 和 `user/user.h`。调用 `setscheduler(SCHED_RT, 1)` 可将自身切换为 1 级实时进程，`setscheduler(SCHED_FAIR, 0)` 恢复默认策略。返回 0 表示成功，非法参数或 MLFQ 模式返回 -1。只能调整自身，不能请求 Idle。新进程默认使用普通类 0 级，exec 保持策略。原有 `setpriority(level)` 只改变当前类内的级别。`schedinfo(&s)` 提供策略、级别、运行 tick、调度次数、虚拟运行时间和当前核的空闲次数。

本实验没有实时权限控制或带宽限制。若实时进程持续占满所有可用 CPU，普通进程可能饥饿。时钟中断负责检查抢占，跨核唤醒没有额外发送 IPI。验收命令见[清单](docs/CHECKLIST.md)。

## 任务 2 网络（Tulip 网卡与 UDP）

详见 [README.lab2.md](README.lab2.md)。要点：`kernel/tulip.c` 完成 PCI 配置、DMA 收发环和中断（IRQ 32，仅交给 CPU 0）；`kernel/net.c` 处理 ARP 和未分片 IPv4 UDP，最多绑定 32 个端口、每端口 16 个包；新增系统调用 `bind/unbind/send/recv`（39–42）。`make qemu` 不接网卡；`make qemu-net` 接入网卡并把主机 UDP 32000/32001 转发到来宾 2000/2001。运行 `make test-net` 自动完成：启动、`udpcheck`、`udp_host.py`，需看到 `tulip: ready`、`host: PASS`、`udpcheck: PASS`。

## 任务 4 mmap

`mmap/munmap`（37/38）。`sys_mmap` 只登记 VMA（每进程 16 个，区间 `[MMAPBASE, MMAPTOP)` 自顶向下分配，堆上限为 `MMAPBASE`），缺页时由 `vma_fault` 分配并从文件读入一页。`MAP_SHARED` 在 `munmap`/`exit` 时只写回 `PTE_D` 置位的页，且不超过文件大小；`MAP_PRIVATE` 在 fork 时复用 COW。`vma_fork` 最后才 `filedup`，`exit`/`exec` 调 `vma_exit` 清理。测试：`mmaptest`（官方）和 `mmapcowtest`（验证私有 COW、脏页回写、共享可见、exec 清理）。

## 系统调用编号（合并后）

22 trace、23 sysinfo、24 interpose、25 sigalarm、26 sigreturn、27 cpupin、28 rwlktest、29 schedinfo、30 setpriority、31 symlink、32 pgpte、33 kpgtbl、34 pgaccess、35 kptree、36 backtrace、37 mmap、38 munmap、39 bind、40 unbind、41 send、42 recv、**43 setscheduler**。

合并时任务 2 与任务 3 各自使用了 39 号，已把任务 3 的 `setscheduler` 改为 43。位掩码为 64 位，`trace`/`sandbox` 可覆盖到 43。

## 合并说明

- 以任务 1（含 mmap）为共同基线做三方合并。冲突只出现在 `syscall.h`、`user/user.h`、`user/usys.pl`、`kernel/defs.h` 的"文件末尾追加"处，已保留双方内容；其余文件（`Makefile`、`proc.c`、`trap.c`、`syscall.c`）自动合并无冲突。
- 任务 3 的 `MLFQ` 开关默认为 0，所以**默认构建不含 `schedtest`/`starvetest`**。验收任务 1 第 ⑧ 项时用 `make qemu MLFQ=1` 或 `make test-final MLFQ=1`。
- 默认构建的 `make test-final` 约需 4.5–5 分钟（任务 3 的全局 FIFO 调度队列使整套回归比原先的 95 秒慢），不是合并引入的：任务 3 原版单独运行同样约 266 秒。
- `rwlktest` 是带时序假设的压力测试，合并后整套回归中出现过一次"读者越过等待的写者"的偶发失败，重跑和连续 8 次均通过。
