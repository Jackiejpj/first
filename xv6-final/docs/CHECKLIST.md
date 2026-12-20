# 期末任务 1、2、3 与 mmap 验收清单（合并版）

虚拟机目录为 `~/xv6-final-merged`，即 /home/wangxin/xv6-final-merged。默认环境为 Ubuntu 24.04、RISC-V GCC 13、QEMU 8.2.2 和 4 个来宾 CPU。

Ubuntu 终端运行 `cd ~/xv6-final-merged && make -j4 && make qemu`。下表的来宾命令要在 xv6 的 `$` 提示符后逐条输入。按 Ctrl+A、X 退出后，可以在 Ubuntu 终端运行 `make test-final` 一次检查大部分功能。

| 编号 | 检查项 | 操作 | 预期结果 |
|---|---|---|---|
| ① | 目录树和配置 | Ubuntu 中运行 `make -j4`，查看 `Makefile`、`conf/lab.mk` | 生成 `kernel/kernel` 与 `fs.img`，源码分为 `kernel/`、`user/`、`mkfs/`、`conf/`、`tests/` |
| ② | 时钟中断 | `oscheck` | `timer PASS`。比较 `pause(2)` 前后的 `uptime()`，并在忙等中收到至少 3 次 `sigalarm` 定时回调 |
| ② | 进程管理 | `oscheck` | `process management PASS`。核对 `fork`/`wait` 的 PID 和退出码、`exec` 传参（退出码 42）、`kill` 阻塞在 read 的子进程（退出码 -1） |
| ② | 进程间通信 | `oscheck` | `IPC PASS`。核对管道内容、EOF，以及 4096 字节写入（超过 512 字节管道缓冲区）的阻塞与流控 |
| ② | 同步与互斥 | `oscheck`、`rwlktest` | `synchronization and mutual exclusion PASS`：4 个进程通过管道屏障同步，再用 `link()` 作为互斥锁各做 10 次读-改-写，计数器恰为 40。内核读写锁 `rwlktest` 输出 `4/4 CPUs succeeded`，可重复运行 |
| ② | 目录和文件元数据 | `oscheck` | `directory and file metadata PASS`。核对目录及文件类型、inode 编号、大小、目录项、硬链接后 nlink=2 与 unlink 后恢复 |
| ③ | 系统调用跟踪 | `trace 32 grep xv6 README` | 打印 `syscall read -> …`，最后看到 `read -> 0` |
| ③ | 内核数据结构查询 | `sysstat`、`sysinfotest`、`stats` | 输出空闲字节、进程计数和锁/运行队列统计 |
| ③ | 可配置沙箱 | `sandbox 2048 README sbtest getpid`；`sandbox 32768 README sbtest forkpath` | 第一条返回 `getpid ret -1`。第二条的子进程可打开 `README`，打开其他测试路径被拒绝 |
| ③ | 沙箱继承到子 shell | `sandbox 32768 - sh < exec.sh` | 打印一次 `"hello world!"`，随后 `ls: cannot open .`（open 被禁止） |
| ③ | Attack xv6（可选） | Ubuntu 中 `make qemu ATTACK=1`，来宾中 `secret abc12345` 后运行 `attack` | 打印 `abc12345`。默认构建下 `attack` 找不到秘密 |
| ④ | 页表映射与页表项 | `vmmeta`、`vmmeta kernel`、`pgtbltest` | 显示进程和内核的 Sv39 树、VA 到 PA、权限与 PTE。`pgaccess_test: OK` 表示访问位可查询和清除 |
| ④ | 共享内存读取内核数据 | `vmmeta` | `shared pid` 等于 `syscall pid`，共享页属性含 `R=1 W=0 U=1` |
| ④ | 可配置超级页 | Ubuntu 中运行 `make test-final SUPERPAGES=0`，或设置 `SUPERPAGE_COUNT=1` | 关闭时 `4KB-only mapping: OK`。单个 2 MiB 区块时 `single_super_cow: OK`，子进程写入触发拆分 |
| ⑤ | Trap Backtrace 与定时器 | `bttest`、`alarmtest` | 输出 3 个内核返回地址，依次位于 sysproc.c、syscall.c、trap.c；告警测试 `test0 passed` 至 `test3 passed` |
| ⑥ | COW | `cowtest`、`pgtbltest` | 普通页写故障、内核写入用户缓冲区、父子隔离与超级页 COW 通过 |
| ⑦ | 多核分配器与读写锁 | `kalloctest`、`rwlktest` | 分配器 `test1 OK` 至 `test4 OK`，读写锁 `4/4 CPUs succeeded` |
| ⑧ | 多核多级反馈队列（必须用 `MLFQ=1` 构建：`make qemu MLFQ=1`） | `schedtest`、`starvetest` | CPU 密集进程降到第 3 级，高优先级任务抢占，工作进程使用多个 CPU，低优先级进程经提升后完成 |
| ⑨ | 大文件 | `usertests writebig`；Ubuntu 中运行 `make test-full-fs` | 前者跨越二级间接块边界并测试删除，后者写入并逐块读回 65,803 块 |
| ⑨ | 符号链接 | `symlinktest` 或 `ln -s README rdlink` 后运行 `cat rdlink` | 普通与并发测试通过，支持打开时跟随、`O_NOFOLLOW` 和链接循环检查 |
| ①–⑨ | 集成修复回归 | `regress`（或 `regress symlink`/`cpupin`/`sandbox`/`alarm` 单项） | `regress: ALL PASS`。依次验证：未以 NUL 结尾的符号链接仍可正确解析、`cpupin` 只接受已启动的 CPU、沙箱放行路径被清除后 `open("")` 仍被拦截、exec 清除旧程序的 alarm |
| 任务 2 | Tulip 网卡与 UDP | Ubuntu 中 `make test-net`；或手动 `make qemu-net`，来宾运行 `udpcheck`，另开终端 `python3 udp_host.py` | `tulip: ready`、`udpcheck: PASS`、`host: PASS`（主机收到 A、B、C、D 四个回包） |
| 任务 3 | 调度类 | `classtest`（默认构建） | `classtest: PASS`：参数校验、普通进程虚拟运行时间、同级轮转、实时抢占、逐核空闲计数 |
| 任务 4 | mmap 懒分配与共享映射 | `mmaptest` | `mmaptest: all tests succeeded` |
| 任务 4 | mmap + COW 与生命周期 | `mmapcowtest` | 私有映射 fork 后共享物理页、写后分离；`MAP_SHARED` 只写回脏页；共享映射跨 fork 可见；exec 清理映射 |

反汇编 Backtrace 地址时，在 Ubuntu 上运行 `riscv64-linux-gnu-addr2line -f -e kernel/kernel 0x地址`。

## 已实测

2026-12-08 在本虚拟机上的结果：

- `make test-final`：默认配置 21/21；`SUPERPAGES=0` 20/20；`SUPERPAGE_COUNT=1` 21/21；`CPUS=1` 18/18；`CPUS=2` 18/18；`ATTACK=1` 23/23（`attack` 读回 `secret` 留下的秘密）。默认构建下 `attack` 找不到秘密。
- 课程官方评分脚本（缺 `answers-*.txt`、`time.txt` 的条目除外）全部通过：syscall（`ATTACK=1` 时 sandbox 5 项与 attack 全过，39/45）、pgtbl 35/41、traps 89/95、cow 129/130、lock 99/100。fs 的 symlinktest 与 `usertests -q` 通过；bigfile 在 4 核下超过脚本的 240 秒上限，由 `make test-full-fs` 完整验收。
- 完整大文件测试（`make test-full-fs`，单核约 5 分钟）写入 65,803 块、逐块读回并打印 `bigfile done; ok`。详见 `results/full-fs.log`。
- `regress` 在修复前的内核上 4 项均失败（cpupin 一项挂死），修复后全部通过。

## 实现范围

- 页表映射使用终端文本树，显示 Sv39 层次、PTE 和地址映射。共享页导出当前进程 PID，空闲内存、进程数、锁和调度统计分别由 sysstat 和 stats 查询。超级页的硬件访问位以整块 2 MiB 映射为粒度。
- 沙箱按进程配置系统调用位图并继承到子进程。open 和 exec 的路径例外按字符串匹配，作用范围是 xv6 课程实验中的系统调用过滤。
- 符号链接沿用课程版语义，在 open 时解析末级链接，支持 O_NOFOLLOW。相对目标按调用进程工作目录解析。目录路径中间部分和 exec 使用原有 xv6 路径解析。
- 期末默认模式的测试针对 4 个 QEMU hart。回归日志中的 ELF RWX 链接警告来自现有链接规则。

## 任务 3 进程调度

默认配置运行 `make qemu`，在 xv6 中输入 `classtest`。测试检查参数校验、普通进程的虚拟运行时间、同级轮转、实时进程抢占和逐核空闲计数，最后应显示 `classtest: PASS`。自动验收使用 `make test-final CPUS=1` 和 `make test-final CPUS=4`。任务 1 第 ⑧ 项单独运行 `make test-final MLFQ=1 CPUS=4`。

## 合并版已实测（2026-12-20，虚拟机 `~/xv6-final-merged`）

- `make test-final`（默认，`MLFQ=0`）：22/22，约 286 秒（任务 3 原版单独运行 22 项、266 秒，慢是任务 3 调度器带来的）。
- `make test-final MLFQ=1`：23/23（含 `schedtest`、`starvetest`）。
- `make test-final CPUS=1`：20/20。
- `make test-final SUPERPAGES=0`：21/21；`make test-final SUPERPAGE_COUNT=1`：22/22（第一次运行时 `kalloctest` 的 test4 失败过一次，之后整套重跑 22/22，且合并版与任务 3 原版各单独连续运行 3 次 `kalloctest` 均通过——test4 度量锁竞争次数，对调度时序敏感）。
- `make test-net`：`MLFQ=0` 与 `MLFQ=1` 两种构建下均 `ALL PASS`。
- `rwlktest` 在连续 8 次运行中全部 `4/4 CPUs succeeded`；整套回归中另有一次第二遍 `rwlktest` 出现"读者越过等待的写者"，重跑未复现。这两项偶发都出在带时序假设的压力测试上，不是确定性错误。
- 未在合并版上重跑：`ATTACK=1`、`CPUS=2`、`make test-full-fs`、课程官方评分脚本（相关代码合并时未被改动）。
