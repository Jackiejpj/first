# 任务 5 · 进程沙箱与拒绝事件审计

在 xv6-final 运行 `make test-final` 做自动回归，或用 `make qemu` 启动后逐行运行以下命令。

```sh
sbsecure
sandbox --readonly rm README
sandbox --protect README cat README
sandbox --hide README cat README
sandbox --no-network udpcheck
sandbox --strict echo hello
sandbox --deny 2048 sbtest getpid
sandbox --allow 65668 echo hello
seclog
```

`sbsecure: PASS` 表示文件别名、已有描述符、策略叠加、冲突映射、fork/exec、网络和审计检查通过。只读模式下删除失败，protect 允许读取，hide 拒绝读取。禁网时 udpcheck 在 bind 阶段失败。最后两条掩码命令分别让 getpid 返回 -1 和允许 echo 输出。掩码为十进制，位号见 kernel/syscall.h，allow 需要包含 exec，exit 始终保留。strict 的白名单见 user/sandbox.c。旧版 `sandbox mask path command` 保留原有路径例外语义。

## 策略边界

- `sbpolicy(mode, fd, deny_mask)` 追加限制，与旧 interpose 的路径例外独立。fork 复制策略并增加 inode 引用，exec 保留策略，退出时释放。每条进程继承链最多保护一个普通文件，可从只读收紧为隐藏。再次指定其他 inode 会失败。
- protect/hide 通过打开的 fd 绑定 inode。硬链接、相对路径和跟随符号链接的 open 均检查最终对象。禁止对该对象做硬链接和删除。hide 还会禁止读取、执行和映射。它不隐藏目录项或元数据，不撤回已读取的内容，也不保护其他进程替换到原路径的新对象。
- readonly 禁止文件写入、创建、截断、目录修改和可写共享映射，保留控制台、管道与私有映射。策略与已有 VMA 冲突时原子地拒绝安装。no-network 禁止 bind、unbind、send、recv。
- seclog 按新到旧读取最近 32 条拒绝记录。每条记录单独加锁，序号可识别并发更新。新策略禁止读取审计，xv6 没有用户身份隔离，其他未受限进程仍可查看。记录不持久化。
- 这是自愿收紧的进程级限制，不能隔离其他进程提供的代理服务，也不提供配额或完整的多用户安全边界。
