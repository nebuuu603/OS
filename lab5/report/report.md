# 操作系统实验报告

## 实验基本信息

| 项目 | 内容 |
| --- | --- |
| 实验名称 | Lab 5 用户程序 |
| 小组成员 | 2411843 王鹏钧、2412854 于子朔、2412855 张雅程 |
| 实验记录 | 2026-11-25 至 2026-12-02（根据仓库提交记录） |
| 源码目录 | `OS/lab5/code` |
| 验证版本 | `44baa1f` |
| 评分结果 | QEMU 4.1.1 下仓库当前 `make grade` 得分 **130/130** |

### 小组分工

| 成员 | 负责模块 | 主要成果 |
| --- | --- | --- |
| 2411843 王鹏钧 | 模块一系统调用与 Trap、模块四进程控制 | 搭建系统调用分发和双向切栈，完成 `exit`、`yield`、`kill` 等控制接口的初始实现。 |
| 2412854 于子朔 | 模块二首个用户进程的创建与装载 | 完成 ELF 装载与 U 态启动、`do_wait` 和进程回收联调，修正 Trap 返回及页表操作。 |
| 2412855 张雅程 | 模块三用户进程复制、进阶实现与验证 | 完成用户 fork、地址空间复制和 COW，补齐写缺页与内核写回，并验证评分和双 GDB 调试。 |

模块四的 `do_exit` 与模块二的 `do_wait` 共同实现退出和回收。模块三联调补齐了时钟触发调度和 COW 退出码写回。 [成员 B 实验记录](../MEMBER_B.md) · [成员 C 实验记录](../MEMBER_C.md)

---

## 一、实验目的

1. 在 Lab 4 内核线程和调度的基础上，运行具有独立用户地址空间的程序。
2. 理解 RISC-V U/S 态切换、系统调用 ABI、Trap 现场保存以及 `sret` 恢复过程。
3. 掌握 ELF 段装载、BSS 清零、用户页权限和栈保护页的建立过程。
4. 实现 fork、exec、exit、wait 及 yield、kill，验证父子进程返回值、休眠唤醒和资源回收。
5. 实现写时复制（COW），验证共享页权限、首次写入隔离、引用计数和失败回滚。
6. 使用 QEMU 与双 GDB 关联用户指令、内核 trapframe 和模拟器的特权级状态。

---

## 二、实验环境

### 2.1 软件与工具

| 项目 | 实际验证环境 |
| --- | --- |
| 宿主系统 | Windows，使用 WSL 2 Ubuntu 22.04 |
| 交叉编译器 | `riscv64-unknown-elf-gcc` 10.2.0 |
| 模拟平台 | QEMU `virt`，RV64，单核实验 |
| 主评分与模块三回归 | QEMU 4.1.1 |
| 模块二回归 | QEMU 6.2、OpenSBI 0.9 |
| 双 GDB | 宿主 `gdb` 调试带符号的 QEMU 4.1.1，来宾 `gdb-multiarch` 调试 uCore 和用户 ELF |

QEMU 4.1.1 双调试串口记录显示固件为 OpenSBI v0.4。评分与双调试使用同一 QEMU 版本，模块二回归的环境见成员记录。 [QEMU 版本](logs/dual-gdb/qemu-version.log) · [固件与内核串口输出](logs/dual-gdb/serial.log) · [模块二环境](../MEMBER_B.md#运行与验证)

### 2.2 AI 辅助工具记录

Lab 5 的附档记录了各模块的规格与整理后的提示词。成员 C 的记录保留了从普通复制到启用 COW 的约束和联调问题。本报告按这些来源整理提问要点。 [规格与提示词记录](prompt.md) · [模块三实验记录](module3.md)

---

## 三、实验整体逻辑分析

### 3.1 本章节的逻辑主线

Lab 1 的启动流程将控制权交给内核，Lab 2 提供物理页分配和 Sv39 页表，Lab 3 提供 Trap 入口和时钟中断，Lab 4 提供 PCB、内核栈、首次运行现场和调度。本实验在这些接口上建立用户映射，通过同一条 Trap 返回路径启动用户程序并恢复系统调用后的现场。

~~~text
kern_init → proc_init → idleproc / initproc
    → schedule → init_main → kernel_thread(user_main)
    → kernel_execve → do_execve → load_icode
    → forkrets → __trapret → sret → 用户 ELF 的 _start → main
        → ecall → __alltraps → trap → syscall → 对应处理函数
        → __trapret → sret → 用户程序继续执行
        → exit → PROC_ZOMBIE → 父进程或 init 经 wait 回收
~~~

`context` 保存调度切换需要的内核执行现场，`trapframe` 保存 Trap 返回所需的通用寄存器、状态和 PC。新进程首次运行时，`switch_to` 先恢复其 `context` 进入 `forkret`，随后由 `forkrets` 和 `__trapret` 恢复其 `trapframe`。

### 3.2 功能的逐步实现

1. 建立 U/S 态双向切栈和系统调用分发，在 Trap 返回时恢复用户寄存器。
2. 由 init 创建过渡线程，校验 ELF 并映射各段与用户栈，完成第一次 U 态执行。
3. 实现 PCB、内核栈和地址空间复制，区分共享整个 `mm`、独立深拷贝与 COW 页共享。
4. 衔接退出、等待、唤醒、孤儿接管和时钟调度，形成完整的进程生命周期。
5. 接通 COW 写缺页和内核写回，通过 QEMU 验证隔离、失败回滚与内存回收。

### 3.3 核心文件与模块

| 文件 | 核心作用 |
| --- | --- |
| [`user/libs/syscall.c`](../code/user/libs/syscall.c)、[`kern/syscall/syscall.c`](../code/kern/syscall/syscall.c) | 用户态系统调用封装、内核分发表及参数转发。 |
| [`kern/trap/trapentry.S`](../code/kern/trap/trapentry.S)、[`kern/trap/trap.c`](../code/kern/trap/trap.c) | 双向切栈、现场保存与恢复、异常分发和用户态返回前的调度检查。 |
| [`kern/process/proc.c`](../code/kern/process/proc.c)、[`kern/process/switch.S`](../code/kern/process/switch.S) | ELF 装载、fork、exec、退出与回收，以及调度上下文切换。 |
| [`kern/mm/vmm.c`](../code/kern/mm/vmm.c)、[`kern/mm/pmm.c`](../code/kern/mm/pmm.c) | VMA 复制、物理页映射和引用管理、COW 缺页与用户缓冲区写回。 |
| [`kern/schedule/sched.c`](../code/kern/schedule/sched.c) | 就绪状态迁移、轮转扫描与调度。 |
| [`Makefile`](../code/Makefile)、[`tools/user.ld`](../code/tools/user.ld)、[`tools/grade.sh`](../code/tools/grade.sh) | 用户 ELF 构建与嵌入、QEMU 启动和用例评分。 |

---

## 四、实验内容与实现

### 4.1 功能模块一 · 系统调用与 Trap

用户库将系统调用号放入 `a0`、参数放入 `a1`–`a5`，执行 `ecall`。来自 U 态时，`__alltraps` 用 `sscratch` 中保存的内核栈顶交换 `sp`，并将原用户 `sp` 存入 trapframe。进入内核后将 `sscratch` 清零，S 态再次 Trap 时沿用当前内核栈。

`exception_handler` 在 U 态 `ecall` 分支把 `tf->epc` 加 4。内核 `syscall` 读取 trapframe 中的调用号与参数，检查数组边界及空表项，非法调用号返回 `-E_INVAL`。处理函数把结果写回保存的 `a0`。指针参数按具体接口检查，例如 `wait` 初查退出码指针，用 `copy_to_user` 确认写回涉及的实际映射。

返回时 `__trapret` 根据 `SPP` 设置 `sscratch`，恢复 `sstatus`、`sepc` 和寄存器，最后恢复保存的 x2，再执行 `sret`。联调发现旧恢复流程会把内核栈顶装入用户 `sp`，并覆盖已恢复的 `s0`。修正后，用户程序能够沿原栈继续执行。 [Trap 入口与返回源码](../code/kern/trap/trapentry.S) · [模块二联调记录](../MEMBER_B.md#与已有代码衔接的修正)

**验收规格与提示词要点。** 分别跟踪 U/S 态的 Trap 入口与返回，列出 `sp`、`sscratch`、`SPP`、`epc` 和 `a0` 的变化。检查非法系统调用号、系统调用后续指令及非法用户缓冲区。

### 4.2 功能模块二 · 创建、装载并启动第一个用户进程

1. **构建与引导。** `tools/user.ld` 将用户程序链接为静态 ELF，构建系统将 ELF 字节嵌入内核镜像。QEMU 装入内核镜像后，`init_main` 创建过渡线程 `user_main`。默认启动 `hello`，测试构建通过 `TEST` 选择其他程序。
2. **校验与装载。** `load_icode` 校验 ELF64、小端、RISC-V 可执行文件和程序头表。对 `PT_LOAD` 检查文件范围、虚拟地址范围、栈冲突、对齐及段页重叠。根据段标志建立 VMA 与页权限，先清零目标页，再复制文件内容，从而处理 BSS、非页对齐段首和段尾。
3. **建立用户现场。** 用户栈位于 `USTACKTOP` 下方，预分配可用栈页，最低页保留为无映射的保护页。设置 `tf->epc=e_entry`、`tf->gpr.sp=USTACKTOP`、`SPP=0` 和 `SPIE=1`，切到用户页表，并同步地址翻译和指令取值。首次启动经 `forkrets` 进入用户 ELF 的 `_start`。
4. **替换映像。** `do_execve` 保留当前 PCB 与 PID。用户传入的 ELF 可能位于旧地址空间，先将其复制到内核缓冲区，再切回内核页表并释放旧映像的引用。如果新映像装载失败且旧映像已卸下，则以装载错误码退出。装载中途申请的映射、页表和 VMA 由失败路径回收。

联调进一步修正了 Sv39 非叶子 PTE 的保留位、页表清理和 `print_pgdir` 的大页识别。模块二自测验证了格式错误、非页对齐拷贝、跨页 BSS、深调用栈、真实 exec 替换及分配失败回滚。 [模块二实现说明](../MEMBER_B.md) · [内核自测](logs/module2-cow-regression/internals-qemu.log) · [用户态自测](logs/module2-cow-regression/module2-qemu.log)

**验收规格与提示词要点。** 对照 ELF 程序头说明每次校验和资源获取，写明入口必须落在可执行段、用户栈最低页未映射、BSS 清零和失败后页数恢复，并用真实 U 态程序验证返回路径。

### 4.3 功能模块三 · 用户进程复制

`do_fork` 依次检查进程数量上限、分配 PCB 和内核栈、调用 `copy_mm`，再由 `copy_thread` 在子进程内核栈顶建立 trapframe 和首调度现场。所有可能失败的初始化完成后，才分配 PID、登记哈希表和亲属链并唤醒子进程。中途失败按获取顺序的反向释放。

| 场景 | `copy_mm` 或页复制的行为 |
| --- | --- |
| 内核线程 | 当前 `mm=NULL`，沿用内核地址空间。 |
| `CLONE_VM` | 共用同一 `mm` 和页表，增加 `mm_count`。 |
| 用户 `fork()` | 分配新的 `mm` 和根页表，复制 VMA，调用 `dup_mmap_cow` 共享已映射数据页。 |
| 普通深拷贝接口 | `dup_mmap` 调用非共享的 `copy_range`，复制已有物理页并保留地址空洞。源页带 COW 时，新私有页恢复可写。 |

用户 fork 的 `stack=0` 表示继承原用户 `sp`。联调按 `SPP` 区分用户进程与内核线程，避免子进程以子内核栈地址作为用户栈。父进程通过系统调用返回子 PID。子 trapframe 的 `a0` 被设为 0，`epc` 继承已推进的值。父子从同一个用户虚拟地址继续执行，访问各自页表中的映射。

**验收规格与提示词要点。** 检查父子返回值、用户 `sp`、保护页、`mm_count` 和物理页引用。用进程限额、有限空闲页和多层 fork 验证失败路径、最终进程数及空闲页恢复。 [模块三实现与提示词](module3.md) · [fork 内核自测](logs/module3-qemu411/internals-qemu.log)

### 4.4 功能模块四 · 调度与进程生命周期

1. **主动让出与时钟调度。** `do_yield` 设置 `need_resched`。S 态时钟中断重设下一事件并请求调度。来自用户态的 Trap 在返回前读取该标志，`schedule` 从当前进程之后轮转查找 `PROC_RUNNABLE`，没有可运行进程时回到 idle。
2. **终止与唤醒。** `do_kill` 给目标设置 `PF_EXITING`，必要时唤醒睡眠进程。用户态返回路径检查退出标志并以 `-E_KILLED` 结束目标。等待中的进程被唤醒后也会检查该标志。
3. **退出与孤儿接管。** `do_exit` 切回内核页表，解除对用户 `mm` 的引用并在引用归零时释放。随后保存退出码、进入 `PROC_ZOMBIE`、唤醒正在等待的父进程，并将孤儿移交给 init。此时保留正在使用的内核栈和供父进程查询的 PCB。
4. **等待与最终回收。** `do_wait(0, ...)` 查找任意子进程，正 PID 则仅查找指定子进程。检查和进入 `WT_CHILD` 睡眠在同一关中断区间，唤醒后重新检查。若找到僵尸子进程，先写回退出码，再移除哈希表和进程链节点，释放子进程的内核栈和 PCB。写回失败时保留该子进程供后续等待。

**验收规格与提示词要点。** 分别覆盖先 wait 后 exit、先 exit 后 wait、指定 PID、退出码写回和孤儿接管。对纯计算子进程用 `spin` 验证时钟触发调度，用 `waitkill` 验证睡眠者唤醒与退出回收。 [退出与等待自测](logs/module2-cow-regression/internals-qemu.log) · [spin](logs/module3-qemu411/spin-qemu.log) · [waitkill](logs/module3-qemu411/waitkill-qemu.log)

### 4.5 Challenge · 写时复制与权限检查

COW 使用 Sv39 软件位 `PTE_COW=0x100` 记下原先可写的共享映射。fork 先为全部 VMA 预分配子进程所需的页表，再提交物理页共享，确保预分配失败时父页表与物理页引用保持原值。

| 状态与事件 | 处理结果 |
| --- | --- |
| 私有可写页发生 fork | 父子映射同一物理页，引用加一。双方清 `W`、置 `PTE_COW`，刷新父映射的 TLB。 |
| 共享 COW 页再次 fork | 增加物理页引用，保留 COW 标志和只读权限。 |
| 原本只读的页面发生 fork | 共享物理页，保持只读及原执行权限，`PTE_COW` 保持清零。 |
| 合法写缺页，物理页引用大于 1 | 分配新页并复制整页，将当前映射改为私有可写页，清 `PTE_COW`，减少旧页引用。 |
| 合法写缺页，物理页引用为 1 | 保留原物理页，在当前 PTE 恢复 `W`、清 `PTE_COW`，刷新 TLB。 |
| 写入只读页或无有效映射的地址 | 用户进程以 `-E_FAULT` 退出。 |
| 写缺页复制时分配失败 | 保持共享 PTE 和旧页引用原值，故障进程以 `-E_NO_MEM` 退出。 |

`cow_store_fault` 使用 trapframe 的 `tval` 定位故障地址，在 mm 锁内核对 VMA 权限及 PTE。成功处理后保留 `epc`，由 `sret` 重试原写指令。内核的 `copy_to_user` 在写退出码之前逐页确认实际映射并处理 COW。跨页缓冲区的后一页缺失时，前页即使已建立私有映射，字节内容仍保持原值，其他进程共享的原页也不受影响。

结合 Dirty COW 的防御性分析，内核需要同时确认 VMA 的逻辑写权限和实际写入所用的 PTE。私有化、更新页表、引用管理与写入需遵守同一套同步规则。本实验验证范围为单核匿名页的权限检查、写入隔离和失败处理。 [COW 用户态自测](logs/module3-qemu411/module3-qemu.log) · [COW 内核自测](logs/module3-qemu411/internals-qemu.log)

### 4.6 Challenge · 特权级切换的双 GDB 跟踪

#### QEMU 4.1.1 双 GDB 实测

宿主 GDB 调试带符号的 QEMU 4.1.1，来宾 GDB 连接同一 QEMU 进程的 GDB stub，加载 `bin/kernel` 与 `obj/__user_exit.out` 的符号。以 `a0=2` 锁定 fork 的 `ecall`，对照异常分发和父子返回现场。

| 观察位置 | 实测结果 |
| --- | --- |
| 来宾用户 `ecall` | `pc=0x800104`、`a0=2`、`sp=0x7fffff40`。 |
| 宿主 `riscv_cpu_do_interrupt` | `priv=0`、`cause=8`、`delegated=1`，异常由 U 态发起并委派给 S 态。 |
| 来宾 `do_fork` | `tf->epc=0x800108`、`a0=2`、`cause=8`、`SPP=0`。 |
| 父进程返回 | 宿主 `helper_sret` 记录 `priv=1`、`SPP=0`、`sepc=0x800108`。来宾 PID 为 2，`a0=3`。 |
| 子进程返回 | 宿主记录相同的特权级和返回 PC。来宾 PID 为 3，`a0=0`，`sp` 与父进程的用户虚拟地址相同。 |
| 结束 | 串口出现 `exit pass.` 与 `init check memory pass.`。 |

QEMU 4.1.1 的 `trans_ecall` 生成异常操作并结束翻译块。`riscv_cpu_do_interrupt` 在运行时按当前特权级确定 `ecall` 的异常号，根据 `medeleg` 完成委派，保存 `scause`、`sepc` 和状态位，跳到 `stvec`。内核将保存的 `epc` 加 4，因此父子从下一条指令恢复。 [指令翻译源码](https://github.com/qemu/qemu/blob/v4.1.1/target/riscv/insn_trans/trans_privileged.inc.c#L20-L56) · [异常分发源码](https://github.com/qemu/qemu/blob/v4.1.1/target/riscv/cpu_helper.c#L474-L532)

`trans_sret` 生成对 `helper_sret` 的调用并结束翻译块。helper 以 `sepc` 为返回目标，按 `SPP`、`SPIE` 恢复特权级和中断状态。TCG 的 `in_asm` 日志记录进入翻译的指令，宿主断点记录运行时状态。翻译块可缓存并重复执行，故两类日志的出现次数可能不同。 [返回源码](https://github.com/qemu/qemu/blob/v4.1.1/target/riscv/op_helper.c#L69-L95) · [宿主 GDB](logs/dual-gdb/host-gdb.log) · [来宾 GDB](logs/dual-gdb/guest-gdb.log) · [TCG 指令日志](logs/dual-gdb/tcg-instructions.log) · [串口日志](logs/dual-gdb/serial.log)

---

## 五、测试与验证

### 5.1 编译、启动与复现

以下命令在 WSL 的 `OS/lab5/code` 目录执行。QEMU 4.1.1 的 PATH 与源码构建产物路径取自实验记录，可按安装位置调整。模块二回归使用系统 QEMU 6.2。复跑日志输出到临时目录。

~~~bash
run_logs=$(mktemp -d)
export PATH="$HOME/.local/opt/qemu-4.1.1/bin:/usr/bin:/bin"
qemu-system-riscv64 --version
make -j2
make grade
python3 tools/check_module3.py --logs "$run_logs/module3"
bash tools/check_dual_gdb.sh \
    "$HOME/.local/src/qemu-4.1.1-lab5/build/riscv64-softmmu/qemu-system-riscv64" \
    "$run_logs/dual-gdb"
PATH=/usr/bin:/bin python3 tools/check_module2.py --logs "$run_logs/module2"
~~~

默认 `make qemu` 执行 `hello`。模块二启动记录的关键输出如下。 [启动串口日志](logs/module2-cow-regression/hello-qemu.log)

~~~text
kernel_execve: pid = 2, name = "hello".
Hello world!!.
I am process 2.
hello pass.
all user-mode processes have quit.
init check memory pass.
~~~

### 5.2 `make grade` 评分

QEMU 4.1.1 下，仓库当前评分脚本使用 `-kernel` 加载内核并检查串口，13 个用例均通过，合计 **130/130**。`ba423ae` 版本的评分脚本在同版本 QEMU 下未取得串口输出，日志记录 **0/120**。两个分数分别来自当时的脚本和用例集。 [当前评分日志](logs/cow-grade/qemu-4.1.1-current-grade.log) · [早期评分日志](logs/cow-grade/qemu-4.1.1-original-grade.log)

| 用例 | 覆盖范围 |
| --- | --- |
| `badsegment`、`divzero`、`softint` | 用户态访存和异常用例的输出与结束行为。 |
| `faultread`、`faultreadkernel`、`testbss` | 非法地址读取、用户态读取内核地址、BSS 检查及越界写入。 |
| `hello`、`pgdir`、`yield` | 用户程序入口、PID 与输出、页表打印和主动让出 CPU。 |
| `badarg`、`exit`、`spin`、`forktest` | 无效参数、等待与退出状态、时钟调度及杀死、32 个子进程的创建与回收。 |

### 5.3 模块回归与附加验证

| 检查 | 结果与证据 |
| --- | --- |
| 模块二 5 组回归 | `internals`、`hello`、`yield`、`pgdir`、`module2` 均通过。覆盖 ELF 拒绝、分配失败、写回退出码与回收、真实 exec 替换。 [模块二日志](logs/module2-cow-regression/) |
| 模块三 8 组回归 | `internals`、`module3`、`forktest`、`forktree`、`exit`、`badarg`、`spin`、`waitkill` 均通过。每组都有 `init check memory pass.`。 [模块三日志](logs/module3-qemu411/) |
| 分配失败和 COW | 普通复制与 COW 复制分别限制为 0–7 个空闲物理页，`do_fork` 测试使用 0–12 页预算。检查失败回滚、COW 引用为 1 时复用、写缺页分配失败和跨页写回拒绝。 [内核自测日志](logs/module3-qemu411/internals-qemu.log) |
| 非法访存附加运行 | `faultread`、`faultreadkernel`、`testbss` 分别单独运行，串口均确认用户进程退出后通过内存回收检查。 [faultread](logs/cow-grade/faultread-qemu.log) · [faultreadkernel](logs/cow-grade/faultreadkernel-qemu.log) · [testbss](logs/cow-grade/testbss-qemu.log) |
| 双 GDB | 脚本核对 U 态 `ecall` 委派、来宾 `do_fork` 的 `epc`、父子不同的 `a0` 和程序正常结束。 [断言脚本](../code/tools/check_dual_gdb.sh) · [日志目录](logs/dual-gdb/) |

### 5.4 运行结果图

以下图片根据存档日志的实际输出节选生成。完整记录见 [日志目录](logs/)。

![首个用户程序 hello 的启动、退出和内存回收](images/qemu-hello.png)

![QEMU 4.1.1 的 make grade 评分节选，130/130](images/grade.png)

![双 GDB 的 fork 寄存器与串口输出节选](images/dual-gdb.png)

---

## 六、实验总结与收获

### 6.1 与操作系统原理的对应关系

| 实验知识点 | 对应 OS 原理 | 本实验的体现 |
| --- | --- | --- |
| `ecall`、`sret` 和 trapframe | 受控的特权切换 | 用户通过 ABI 发起系统调用，内核保存现场并决定恢复地址及返回值。 |
| `load_icode` 与 `do_execve` | 进程映像与虚拟地址空间 | exec 保留进程身份，重建代码、数据、用户栈和开始执行的位置。 |
| `copy_mm` 与 COW | 地址空间隔离、延迟复制 | 父子有独立页表，利用只读映射捕获首次写入，通过引用计数决定复制或复用。 |
| `sfence.vma` 与 `fence.i` | 地址翻译与指令同步 | 修改页表的写权限后清理旧翻译，装载代码后同步指令取值。 |
| `PROC_SLEEPING`、`PROC_ZOMBIE`、`WT_CHILD` | 进程状态、同步与生命周期 | 等待者检查条件后睡眠，退出方唤醒；僵尸状态保留退出码及待回收资源。 |
| 先初始化后登记及逆序清理 | 资源管理与失败回滚 | fork 成功后发布进程，临时对象回收后空闲页和进程数恢复。 |

### 6.2 本实验尚未涉及的重要内容

1. 本实验使用单核轮转调度。多核运行队列、远端 TLB 失效和跨核同步属于后续机制。
2. ELF 由内核镜像提供并预先建立段和栈映射。从文件系统装载、动态链接、按需分页及换页属于后续工作。
3. COW 验证使用匿名用户页。文件共享映射、页缓存及其并发修改需要额外的同步机制。
4. 进程控制提供 `kill`、等待和孤儿接管等基本语义。完整信号投递、进程组、凭证和文件描述符生命周期超出本实验范围。

### 6.3 提示词、Bug 与解决过程

| 问题 | 定位与处理 |
| --- | --- |
| fork 后用户栈异常 | 对照 `copy_thread`、`RESTORE_ALL` 和 guest 的 `sp`，分别修正零栈参数继承和 x2 恢复。 |
| COW 首次写入或状态写回失败 | 将 Trap 的 `tval` 接到 COW 处理，合法写入保留 `epc`。退出码写入前逐页确认可写并处理 COW，用跨页测试检查无部分写入。 |
| 进程树压力测试后空闲页数异常 | 检查 PMM 空闲链表插入和 SLOB 的整页回收。修正链表插入后继续遍历的问题，并区分 SLOB 扩容和常规释放，避免刚加入的整页被立即收回。 |
| `spin` 无法继续 | 通过串口定位到子进程忙循环，令每次时钟中断请求调度，父进程恢复后可执行 `kill` 和 `wait`。 |
| 评分无串口和宿主 GDB 参数被优化 | 评分改用 `-kernel` 和串口匹配。双调试切换到稳定的异常分发函数和返回 helper，再用来宾 trapframe 核对 CSR 状态。 |

提示词把状态、执行顺序和失败条件写成可检查的规格。比如 fork 明确要求子 `a0=0`、继承 `epc/sp`、父页在预分配失败后保持原值，并配套检查进程数和空闲页。 [提示词记录](prompt.md) · [实现过程中的排错记录](module3.md#bug-与排查过程)

### 6.4 小组协作说明

模块一的 Trap 返回路径供模块二首次进入 U 态和模块三子进程首次运行使用。模块二在装载时确定用户页地址与权限，模块三据此复制 VMA、共享物理页和处理写缺页。模块四利用父子关系在退出与等待之间传递状态，退出码写回也经过模块三的 COW 检查。

---

## 七、报告要求对照

| 说明内容 | 对应位置 |
| --- | --- |
| 章节逻辑与实现顺序 | 第三节 |
| 各功能模块的核心函数、规格与提示词 | 4.1–4.4、[提示词记录](prompt.md) |
| 进阶实现与原理分析 | 4.5–4.6 |
| 编译、评分与测试证据 | 第五节 |
| OS 原理、实验范围与联调排错 | 第六节 |

## 附录 · 报告相关文件

| 附件 | 内容 |
| --- | --- |
| [`prompt.md`](prompt.md) | 各模块规格、提问示例和实际问题记录。 |
| [`module3.md`](module3.md) | 用户进程复制、COW 状态及失败回滚的实验记录。 |
| [`lab5-答辩复习.md`](lab5-答辩复习.md) | 模块讲解、源码地图与调试演示。 |
| [images/](images/) | 启动、评分及双 GDB 的日志节选图。 |
| [logs/](logs/) | 评分、模块回归及双 GDB 的完整日志。 |
