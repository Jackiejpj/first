# 期末实验二 · Tulip 与 UDP

本目录以 first-master/xv6-final 为基础，保留 LAB=final 和原系统调用。在没有配套 Tulip 模板的情况下，沿用 net-reference 的 kernel/net.h、地址和接口约定，重新实现了驱动与 UDP 队列。实验环境为 xv6 RISC-V 和 QEMU virt，使用指定 PCI 槽，面向 QEMU 用户网络，不适用于物理机。

## 启动

在 Ubuntu 终端一进入本文件所在目录，执行 make -j4 && make qemu-net。
检查启动日志中是否有 tulip: ready irq=32 tx=32 rx=32。若没有，请记录启动命令及 PCI id。
在 xv6 的 $ 后依次运行 oscheck 和 udpcheck。看见 READY 后保持窗口打开。
在同一 Ubuntu 的第二个终端进入本目录，执行 python3 udp_host.py。

## 判读结果

主机向回环端口 32001 先发 D，再向 32000 发 A、B、C。QEMU 分别转发到 2001、2000。
xv6 先从 2000 读三次，再从 2001 读一次，预期依次打印 A B C D。
udpcheck: PASS 表示绑定、接收次序、提交回包及重新绑定检查成功。
主机必须另行出现 host: PASS 才说明四个回包和来源端口都正确。
这组测试能观察等待和唤醒现象，不能单独证明无忙等，具体见 kernel/net.c 的 sleep 和 wakeup。
若超时，保存两个窗口的输出。按 Ctrl+A 后松开再按 x 退出 QEMU。
原来的 make qemu 不连接网卡，仍可运行 oscheck。在 Ubuntu 中可以运行 make test-final 做进一步回归测试。

## 实现范围

- kernel/tulip.c 负责 PCI 配置、DMA 收发环、设备中断。kernel/vm.c 映射 ECAM 和 BAR1，kernel/plic.c、kernel/trap.c 分发中断。
- kernel/net.c 处理 ARP 和未分片 IPv4 UDP，单包有效载荷上限 1472 字节。发送使用 QEMU 网关 MAC。最多同时绑定 32 个端口，每端口 16 个包，队满丢新包。仅绑定进程可以接收和解绑，退出自动回收。
- kernel/syscall.h、kernel/syscall.c、user/usys.pl、user/user.h 接入 39 至 42 号系统调用。
- 测试见 user/udpcheck.c、udp_host.py。运行结果以实际终端输出为准。
