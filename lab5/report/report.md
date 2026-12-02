# Lab5 实验报告

## 实验目标与实现

Lab5 在 Lab4 的内核线程和调度基础上运行用户程序。内核维护用户地址空间，借助 RISC-V `ecall`、trapframe 和 `sret` 实现受控的用户态与内核态切换。

| 模块 | 主要实现 |
| --- | --- |
| 系统调用与异常返回 | 用户库用 `a0` 传编号、`a1`–`a5` 传参。`ecall` 进入内核，先推进 `epc` 再分发系统调用，返回值写入 trapframe 的 `a0`。`trapentry.S` 在用户栈和内核栈之间切换。 |
| 用户进程创建与装载 | `init` 建立过渡线程，`load_icode` 校验 ELF、映射 `PT_LOAD`、清零 BSS，并建立带保护页的用户栈。`kernel_execve` 复用 trap 返回路径，进入用户 ELF 的 `_start`。 |
| 进程复制 | `do_fork` 创建 PCB、内核栈、trapframe 和独立 mm。父进程获得子 PID，子进程获得 `0`。`CLONE_VM` 分支共享整个 mm。普通深拷贝保留在 `dup_mmap`，用户 fork 通过 `dup_mmap_cow` 建立写时复制共享。 |
| 调度及回收 | 时钟中断或 `yield` 请求调度，`kill` 标记退出。`do_exit` 释放用户地址空间并登记退出状态，`do_wait` 取退出码、释放内核栈和 PCB。孤儿进程由 `init` 接管。 |

构建时 `tools/user.ld` 先把用户程序链接成独立的 ELF。内核链接时把 ELF 作为字节数据嵌入镜像，QEMU 加载内核镜像时这些字节随之进入物理内存。真正执行用户程序前，`do_execve` 才根据 ELF 程序头建立进程自己的用户映射。常见操作系统会从文件系统寻找 ELF，通常按需映射文件页并支持动态链接，本实验使用嵌入式静态 ELF 来隔离进程和虚存机制的测试。[ELF 装载说明](lab5-答辩复习.md#5-模块二的装载与第一次进入用户态)

## COW 设计与防御性验证

| 当前状态 | 事件 | 结果 |
| --- | --- | --- |
| 私有可写页 | fork | 父子重复映射同一物理页，引用加一。两边清 `W`、置 `PTE_COW`，失效旧的地址翻译。 |
| 共享 COW 页 | 再次 fork | 新子进程共享同一物理页。引用再加一，所有 COW 映射继续只读。 |
| COW 页，引用大于 1 | 合法写缺页 | 拷贝整页，当前映射改为新物理页，置 `W`、清 `PTE_COW`，减少旧页引用。保留 `epc`，由 `sret` 重试原指令。 |
| COW 页，引用为 1 | 合法写缺页 | 保留物理地址，恢复 `W` 并清 `PTE_COW`，刷新 TLB 后重试。 |
| 真正只读页或无有效用户映射 | 写缺页 | 拒绝写，用户进程以 `-E_FAULT` 退出。 |
| fork 预分配失败或 COW 复制失败 | 分配器返回 `NULL` | fork 失败时回收未发布的子地址空间。写缺页分配失败时共享 PTE 和旧页引用保持原值，故障进程以 `-E_NO_MEM` 退出。 |
| 有效映射 | 退出或更换程序 | 撤销映射，物理页引用归零才释放。 |

`cow_store_fault` 在 mm 锁内检查 VMA 写权限和有效用户 PTE，同时要求只读映射带有 COW 标记。`do_wait` 通过 `copy_to_user` 写退出码，在真正写入前验证整个范围并逐页处理 COW。跨页缓冲区的后一页如果未映射，前一页即使已经为写入完成私有化，仍保持原内容。这个性质由内核测试验证，测试也确认其他共享者的原物理页内容没有改变。

Dirty COW 这一扩展问题的防御性结论是，写权限取决于实际映射和实际写入目标，VMA 的逻辑写权限本身不会授权直接写共享物理页。检查、私有化、更新页表与写入需要遵循同一套锁和引用规则。当前验证覆盖 uCore 单核匿名页面的权限检查、隔离和失败回滚。真实 Dirty COW 涉及 Linux 文件映射与并发内存管理的竞态，本实验不包含这些机制，未复现该漏洞。[设计及状态变更](module3.md) · [防御性测试日志](../validation/module3-qemu411/internals-qemu.log)

## QEMU 4.1.1 双 GDB 实测

宿主 GDB 使用带符号的 QEMU 4.1.1 构建产物，启动 QEMU 后设置 RISC-V 异常分发和 `helper_sret` 的条件断点。guest GDB 通过本地 GDB stub 连接同一进程，加载 `bin/kernel` 和 `obj/__user_exit.out` 的符号，检查 fork 的 `ecall`、内核 trapframe 及父子两次 `sret`。

| 观察位置 | 实测值 |
| --- | --- |
| guest 的用户 `ecall` | `pc=0x800104`，`a0=2`，用户栈 `sp=0x7fffff40` |
| host 的 `riscv_cpu_do_interrupt` | `priv=0`，`cause=8`，`medeleg[8]=1`，由 U 态发起并委派到 S 态 |
| guest 的 `do_fork` | `tf->epc=0x800108`，`a0=2`，`cause=8`，`SPP=0` |
| 父 `sret` | host 看到 `priv=1`、`SPP=0` 和 `sepc=0x800108`。guest 中 PID 为 `2`，`a0=3` |
| 子 `sret` | host 同样看到 `priv=1`、`SPP=0` 和 `sepc=0x800108`。guest 中 PID 为 `3`，`a0=0`，用户栈地址与父进程相同 |
| 程序结束 | 用户侧 `exit pass.`，内核输出 `init check memory pass.` |

QEMU 4.1.1 的 `target/riscv/insn_trans/trans_privileged.inc.c` 中，`trans_ecall` 生成异常操作并结束翻译块。运行时 `target/riscv/cpu_helper.c` 的 `riscv_cpu_do_interrupt` 根据当前特权级确定实际 `ecall` 类型，检查 `medeleg`，再写 `scause`、`sepc` 和相应的状态位，进入 `stvec`。实验内核把保存的用户 `epc` 加 4，避免系统调用返回后重复执行 `ecall`。

`trans_sret` 生成对 `helper_sret` 的调用并结束翻译块。`target/riscv/op_helper.c` 中的 helper 检查权限，取 `sepc` 作为目标 PC，根据 `SPP` 和 `SPIE` 恢复特权级与中断使能。guest 侧显示父子使用同一个返回 PC，却各自恢复了 trapframe 中的 `a0`。TCG 的 `-d in_asm` 日志捕获的是进入翻译过程的 guest 指令，宿主函数断点提供实际执行的证据。翻译块可缓存，因此两类日志的次数不必相等。

调试中函数 `riscv_cpu_set_mode` 在优化构建里对应多个断点位置，有些位置的参数已被编译器优化。最终改为用稳定的异常入口和返回 helper 查看 host 状态，结合 guest trapframe 查验委派后的异常号与来源特权级。另一个细节是不同系统调用可能共用同一条 `ecall`，所以按 `a0=2` 将观察限定到 fork。[宿主 GDB](../validation/dual-gdb/host-gdb.log) · [来宾 GDB](../validation/dual-gdb/guest-gdb.log) · [TCG 指令日志](../validation/dual-gdb/tcg-instructions.log) · [串口日志](../validation/dual-gdb/serial.log)

## 测试与复现

环境为 WSL Ubuntu 22.04、RISC-V GCC 10.2.0、QEMU 4.1.1。以下命令从 Lab5 的 `code` 目录运行。

```bash
export PATH="$HOME/.local/opt/qemu-4.1.1/bin:/usr/bin:/bin"
qemu-system-riscv64 --version
make grade
python3 tools/check_module3.py --logs ../validation/module3-qemu411
bash tools/check_dual_gdb.sh \
    "$HOME/.local/src/qemu-4.1.1-lab5/build/riscv64-softmmu/qemu-system-riscv64" \
    ../validation/dual-gdb
```

当前 `make grade` 使用 `-kernel` 直接启动并检查串口，13 个用例得分 `130/130`。`ba423ae` 原版评分脚本在本机 QEMU 4.1.1 下没有取得串口输出。当前评分对应的脚本和原版脚本分开保留了实验日志。模块三的 8 组回归全部通过，覆盖 COW、嵌套 fork、进程限制、非法参数、等待、杀死和回收。独立的双 GDB 脚本通过断言检查实际输出。[QEMU 4.1.1 当前评分](../validation/cow-grade/qemu-4.1.1-current-grade.log) · [原版评分](../validation/cow-grade/qemu-4.1.1-original-grade.log) · [模块三用户态测试](../validation/module3-qemu411/module3-qemu.log)

## 规格、排错与原理

关键排错包括 fork 中的给定 `stack=0` 时如何继承用户栈、COW 失败时如何保留原 PTE，以及评分脚本如何因 QEMU/GDB 启动问题得不到串口输出。过程和对应的测试见成员报告与提示词记录。[成员 C 实验报告](module3.md) · [规格和提示词](prompt.md)

实验对应的 OS 原理包括系统调用 ABI、分页隔离、进程映像替换、延迟复制、引用计数、上下文切换和父子进程生命周期。当前单核实验没有覆盖跨核 TLB 失效、文件页缓存与映射、换页、持续的用户态信号控制或从文件系统装载 ELF。
