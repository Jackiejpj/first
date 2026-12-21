# 任务 5 · Rust 内核页面所有权

## 构建与验收

在原有 xv6 工具链之外，安装稳定版 Rust 和裸机目标。C 与 Rust 目标都应使用 RV64 双精度硬浮点 ABI（LP64D）。在 xv6-final 下执行以下命令。

```sh
rustup target add riscv64gc-unknown-none-elf
make test-rust
make -j4
make test-final
make test-net
```

Makefile 直接用 rustc 输出 kernel/rustmem.o 并参与内核链接，无第三方 crate。内核路径使用 no_std，无堆分配器依赖。主机测试使用标准库模拟 C 接口。已验证工具链为 rustc 1.100.1 和 riscv64-elf-gcc 16.2。

- `make test-rust` 注入分配、读取、映射和 copyout 失败，核对活动页数。模拟的成功映射先保留一页，再由页表一侧释放。
- 启动时在其他 CPU 和网卡开始分配前自检。检查队列布局、128 次分配清零、满队列拒收、出队和清空，比较前后空闲字节数。通过时输出 `rustmem: zeroing, drop and queue cleanup PASS`。
- 在空闲的 QEMU 中运行 `rustmemtest`。预热页表后循环 256 次私有映射、读文件、检查 EOF 后的 4095 个零字节、写脏和解除映射。前后空闲字节相同才通过。系统级计数可能受其他并发任务影响。
- `make test-net` 在回环地址使用 UDP 32000、32001，测试双端口收包、FIFO、回显、解绑和重绑。

## 所有权与限制

OwnedPage 接管 kalloc 返回的独占 4 KiB 页，使用前清零。Drop 调用 kfree。这样可以同时检查资源未回收和旧数据残留两类问题。原始 C 代码已有多处手动清理，这次重构将这些路径的释放责任集中到类型中。

- mmap 缺页由 C 判断权限和 COW，Rust 在读文件或映射失败时自动释放，成功后转交给原页表回收流程。文件偏移超出 readi 的 32 位范围时拒绝缺页请求。
- UDP 接收队列的槽位拥有页面。C 在 UDP 锁内完成入队、取出或清空，解绑和进程退出都会清空。取出后 C 持有一个临时指针，解锁后必须且只能交还 rust_deliver 一次。复制失败和正常返回都经过 Drop。
- C 仍负责底层分配器、超级页、共享引用计数、发送路径和锁。FFI 指针有效性及锁约束仍需人工审查。上述验证只覆盖接入的路径，不证明整个内核没有泄漏。ATTACK=1 仍保留原 sbrk 教学演示。
