# 操作系统实验报告

## 实验基本信息

| 项目 | 内容 |
| --- | --- |
| 实验名称 | Lab 5 用户程序 |
| 小组成员 | 2411843 王鹏钧、2412854 于子朔、2412855 张雅程 |
| 实验记录 | 2026-11-25 至 2026-12-02（根据仓库提交记录） |
| 源码目录 | `OS/lab5/code` |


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
| 历史调试评分与模块三回归 | QEMU 4.1.1 |
| 模块二回归 | QEMU 6.2、OpenSBI 0.9 |
| 双 GDB | 宿主 `gdb` 调试带符号的 QEMU 4.1.1，来宾 `gdb-multiarch` 调试 uCore 和用户 ELF |

QEMU 4.1.1 双调试串口记录显示固件为 OpenSBI v0.4。历史调试评分与双调试使用同一 QEMU 版本，模块二回归的环境见成员记录。 [QEMU 版本](logs/dual-gdb/qemu-version.log) · [固件与内核串口输出](logs/dual-gdb/serial.log) · [模块二环境](../MEMBER_B.md#运行与验证)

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

**提示词** 

[PROMPT]
在 ucore 内核中完善用户态系统调用的异常接入、分发及各具体系统调用处理链路，实现“用户态 ecall 触发 -> 内核异常接管 -> syscall 分发 -> sys_* 语义转换 -> do_* 执行 -> 返回值写回用户态寄存器”
主要修改 `kern/trap/trap.c` 中的 `exception_handler`，以及 `kern/syscall/syscall.c` 中的 `syscall` 和各个 `sys_*` 处理函数。

1. 在 `exception_handler` 中捕获 `CAUSE_USER_ECALL` 异常，先将 `tf->epc` 前移 4 字节，然后调用 `syscall()`，最后允许调度/返回用户态。
2. 在 `syscall` 中从 `current->tf` 提取 `a0`（系统调用号）及 `a1`~`a5`（参数），校验系统调用号是否在 `syscalls` 分发表合法范围内且对应表项非空，调用对应的 `sys_*` 函数并将返回值写回 `current->tf->gpr.a0`；若编号非法则打印 trapframe 并触发 panic 或返回错误。
3. 在各个 `sys_*` 函数中提取对应参数，对涉及用户态指针的参数（如 `wait` 的 `code_store`、`exec` 的 `name` 与 `binary`）结合 `user_mem_check` 和 `current->mm` 进行合法性检查，再转发给 `do_*` 或底层内核函数完成语义落地，注意同步更新进程上下文（`trapframe`、`mm_struct`、`proc_struct`）。

[RELY]
- 宏定义与常量：`CAUSE_USER_ECALL`、`SYS_exit`、`SYS_fork`、`SYS_wait`、`SYS_exec`、`SYS_yield`、`SYS_kill`、`SYS_getpid`、`SYS_putc`、`SYS_pgdir`。
- 数据结构与全局变量：`current`（当前进程指针）、`current->tf`、`struct trapframe`、`struct pushregs`、`sstatus`、`sepc`、`scause`、`struct mm_struct`、`struct proc_struct`。
- 已有函数与模块：`do_exit`、`do_fork`、`do_wait`、`do_execve`、`do_yield`、`do_kill`、`cputchar`、`print_trapframe`、`user_mem_check`、`print_pgdir`、`user/libs/syscall.c` 中的用户态封装约定。

[GUARANTEE]
必须实现或修改以下函数：
1. `void exception_handler(struct trapframe *tf)` (`kern/trap/trap.c`)
2. `void syscall(void)` (`kern/syscall/syscall.c`)
3. `static int sys_exit(uint64_t arg[])` (`kern/syscall/syscall.c`)
4. `static int sys_fork(uint64_t arg[])` (`kern/syscall/syscall.c`)
5. `static int sys_wait(uint64_t arg[])` (`kern/syscall/syscall.c`)
6. `static int sys_exec(uint64_t arg[])` (`kern/syscall/syscall.c`)
7. `static int sys_yield(uint64_t arg[])` (`kern/syscall/syscall.c`)
8. `static int sys_kill(uint64_t arg[])` (`kern/syscall/syscall.c`)
9. `static int sys_getpid(uint64_t arg[])` (`kern/syscall/syscall.c`)
10. `static int sys_putc(uint64_t arg[])` (`kern/syscall/syscall.c`)
11. `static int sys_pgdir(uint64_t arg[])` (`kern/syscall/syscall.c`)

[SPECIFICATION]
1. `exception_handler(struct trapframe *tf)`：当 `tf->cause == CAUSE_USER_ECALL` 时，必须先执行 `tf->epc += 4`，再调用 `syscall()`；保持其余异常分支的既有处理逻辑不受破坏。
2. `syscall(void)`：读取 `struct trapframe *tf = current->tf`，取 `num = tf->gpr.a0`，将 `tf->gpr.a1`~`tf->gpr.a5` 填入 `uint64_t arg[5]`。检查 `num >= 0 && num < NUM_SYSCALLS` 且 `syscalls[num] != NULL`，若合法则执行 `tf->gpr.a0 = syscalls[num](arg)`；若非法则调用 `print_trapframe(tf)` 并报错处理。
3. `sys_exit(uint64_t arg[])`：从 `arg[0]` 获取退出码 `(int)arg[0]`，调用 `do_exit(error_code)`。
4. `sys_fork(uint64_t arg[])`：获取 `struct trapframe *tf = current->tf` 及当前用户栈指针 `uintptr_t stack = tf->gpr.sp`，调用 `do_fork(0, stack, tf)` 并返回结果（父进程返回子进程 PID）。
5. `sys_wait(uint64_t arg[])`：取 `pid = (int)arg[0]`、`store = (int *)arg[1]`，若 `store != NULL` 需确保在 `do_wait` 内或调用前结合 `user_mem_check` 检查写权限与地址合法性，返回 `do_wait(pid, store)`。
6. `sys_exec(uint64_t arg[])`：取 `name = (const char *)arg[0]`、`len = (size_t)arg[1]`、`binary = (unsigned char *)arg[2]`、`size = (size_t)arg[3]`，检查 `name` 与 `binary` 所在用户内存合法性后调用 `do_execve(name, len, binary, size)` 并返回结果（注意成功替换映像后需保证新 `trapframe` 不被旧返回值覆盖）。
7. `sys_yield(uint64_t arg[])`：调用 `do_yield()` 并返回其结果。
8. `sys_kill(uint64_t arg[])`：取 `pid = (int)arg[0]`，调用 `do_kill(pid)` 并返回其结果。
9. `sys_getpid(uint64_t arg[])`：直接返回 `current->pid`。
10. `sys_putc(uint64_t arg[])`：取 `c = (int)arg[0]`，调用 `cputchar(c)` 输出字符并返回 0。
11. `sys_pgdir(uint64_t arg[])`：调用 `print_pgdir()` 打印当前页目录表信息并返回 0。

### 4.2 功能模块二 · 创建、装载并启动第一个用户进程

1. **构建与引导。** `tools/user.ld` 将用户程序链接为静态 ELF，构建系统将 ELF 字节嵌入内核镜像。QEMU 装入内核镜像后，`init_main` 创建过渡线程 `user_main`。默认启动 `hello`，测试构建通过 `TEST` 选择其他程序。
2. **校验与装载。** `load_icode` 校验 ELF64、小端、RISC-V 可执行文件和程序头表。对 `PT_LOAD` 检查文件范围、虚拟地址范围、栈冲突、对齐及段页重叠。根据段标志建立 VMA 与页权限，先清零目标页，再复制文件内容，从而处理 BSS、非页对齐段首和段尾。
3. **建立用户现场。** 用户栈位于 `USTACKTOP` 下方，预分配可用栈页，最低页保留为无映射的保护页。设置 `tf->epc=e_entry`、`tf->gpr.sp=USTACKTOP`、`SPP=0` 和 `SPIE=1`，切到用户页表，并同步地址翻译和指令取值。首次启动经 `forkrets` 进入用户 ELF 的 `_start`。
4. **替换映像。** `do_execve` 保留当前 PCB 与 PID。用户传入的 ELF 可能位于旧地址空间，先将其复制到内核缓冲区，再切回内核页表并释放旧映像的引用。如果新映像装载失败且旧映像已卸下，则以装载错误码退出。装载中途申请的映射、页表和 VMA 由失败路径回收。

联调进一步修正了 Sv39 非叶子 PTE 的保留位、页表清理和 `print_pgdir` 的大页识别。模块二自测验证了格式错误、非页对齐拷贝、跨页 BSS、深调用栈、真实 exec 替换及分配失败回滚。 [模块二实现说明](../MEMBER_B.md) · [内核自测](logs/module2-cow-regression/internals-qemu.log) · [用户态自测](logs/module2-cow-regression/module2-qemu.log)

**提示词** 

[PROMPT]
完善系统从“纯内核线程运行”过渡到“加载并执行第一个用户程序，并在其退出后完成回收”的完整启动与程序装载链路。
改哪里：修改 `kern/process/proc.c` 中的进程初始化、内核线程创建、进程等待以及程序加载相关函数（`alloc_proc`、`kernel_thread`、`init_main`、`user_main`、`kernel_execve`、`do_execve`、`load_icode`、`do_wait`）。

1. 在 `alloc_proc` 中补全与用户态进程、内存管理及父子/等待状态相关的字段初始化（如 `wait_state`、`cptr`/`yptr`/`optr` 等）。
2. 完善 `kernel_thread` 与 `init_main`：`init_main` 创建 `user_main` 内核线程，并通过 `do_wait(0, NULL)` 循环等待子进程退出，保证所有用户进程结束后内核状态稳定收尾。
3. 在 `user_main` 中通过 `KERNEL_EXECVE` / `KERNEL_EXECVE2` 宏将嵌入镜像中的用户程序二进制符号传给 `kernel_execve`。
4. 在 `kernel_execve` 中搭建向 `trap` 返回路径过渡的上下文（不能仅调用 `do_execve`，需利用内核触发异常/特定寄存器约定配合异常处理进入 `do_execve` 并最终通过 `sret` 返回用户态）。
5. 在 `do_execve` 中检查用户程序名称参数合法性，先回收并销毁当前进程的旧 `mm_struct` 与页表（切换回 `boot_pgdir`），再调用 `load_icode` 装载新程序；若装载失败则报错退出。
6. 在 `load_icode` 中为进程创建新 `mm_struct` 和页目录，解析 ELF 头与程序头表，建立 VMA 映射并分配物理页拷贝代码/数据段及清零 BSS 段，建立用户栈 VMA 并分配栈空间，切换页表（`lsatp`/`lcr3`），最后精确初始化 `current->tf` 的 `gpr.sp`、`epc` 和 `sstatus`。
7. 完善 `do_wait` 的父子关系查找、阻塞等待（`WT_CHILD`）与 `PROC_ZOMBIE` 僵尸子进程回收逻辑。

[RELY]
- 宏定义与常量：`KERNEL_EXECVE`、`KERNEL_EXECVE2`、`KSTACKSIZE`、`USTACKTOP`、`USTACKSIZE`、`SSTATUS_SPP`、`SSTATUS_SPIE`、`PTE_U`、`PTE_R`、`PTE_W`、`PTE_X`、`PTE_V`、`VM_READ`、`VM_WRITE`、`VM_EXEC`、`ELF_MAGIC`、`ELF_PT_LOAD`、`WT_CHILD`、`PROC_ZOMBIE`、`PROC_SLEEPING`。
- 数据结构：`struct proc_struct`、`struct mm_struct`、`struct vma_struct`、`struct trapframe`、`struct elfhdr`、`struct proghdr`。
- 已有函数：`proc_init`、`mm_create`、`mm_destroy`、`setup_pgdir`、`put_pgdir`、`exit_mmap`、`mm_map`、`dup_mmap`、`page_insert`、`pgdir_alloc_page`、`lcr3`/`lsatp`、`user_mem_check`、`set_proc_name`、`wakeup_proc`、`schedule`、`do_exit`、`local_intr_save`/`local_intr_restore`。

[GUARANTEE]
必须实现或修改以下函数：
1. `static struct proc_struct *alloc_proc(void)`
2. `int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)`
3. `static int init_main(void *arg)`
4. `static int user_main(void *arg)`
5. `static int kernel_execve(const char *name, unsigned char *binary, size_t size)`
6. `int do_execve(const char *name, size_t len, unsigned char *binary, size_t size)`
7. `static int load_icode(unsigned char *binary, size_t size)`
8. `int do_wait(int pid, int *code_store)`

[SPECIFICATION]
1. `alloc_proc()`：在 lab4 初始化基础上，将 `proc->wait_state = 0`、`proc->cptr = proc->yptr = proc->optr = NULL`（确保进程树指针和等待状态初值干净）。
2. `kernel_thread(fn, arg, clone_flags)`：构造临时 `trapframe`，设置内核线程执行函数 `fn` 与参数 `arg`（如通过 `s0`/`s1` 传入 `kernel_thread_entry`），设置特权级为内核态（`SSTATUS_SPP` 置位）和中断状态，调用 `do_fork(clone_flags | CLONE_VM, 0, &tf)`。
3. `init_main(void *arg)`：记录当前进程/内存状态基线，调用 `kernel_thread(user_main, NULL, 0)` 启动第一个用户进程前置线程，随后通过 `while (do_wait(0, NULL) == 0);` 等待所有子进程退出并校验资源释放无泄漏。
4. `user_main(void *arg)`：根据编译宏/参数选定测试用户程序二进制符号，使用 `KERNEL_EXECVE`（或 `KERNEL_EXECVE2`）调用 `kernel_execve` 完成从内核线程到用户进程的转换。
5. `kernel_execve(name, binary, size)`：通过内联汇编触发断点/ecall 约定（或依据平台 trap 约定传参调用 `do_execve`），确保在执行 `do_execve` 准备完新 `trapframe` 后能够顺畅接续异常返回路径（`__trapret` -> `sret`），切换到用户态执行。
6. `do_execve(name, len, binary, size)`：若 `name != NULL` 检查用户态地址合法性并复制名称到本地缓冲区；若 `current->mm != NULL`，先切换页表为内核基准页表 `boot_pgdir`（调用 `lsatp(boot_cr3)`），再调用 `exit_mmap(mm)`、`put_pgdir(mm)`、`mm_destroy(mm)` 并置 `current->mm = NULL`；随后调用 `load_icode(binary, size)`，若失败则调用 `do_exit` 退出；成功后调用 `set_proc_name(current, local_name)` 并返回 0。
7. `load_icode(binary, size)`：
   - 确认 `current->mm == NULL`，创建 `mm = mm_create()` 并调用 `setup_pgdir(mm)` 分配页目录。
   - 校验 `elfhdr` 的 `e_magic == ELF_MAGIC`，遍历 `e_phnum` 个 `proghdr`：对 `ELF_PT_LOAD` 段验证 `p_filesz <= p_memsz`，依据权限设置 `vm_flags` 调用 `mm_map` 建立 VMA，逐页调用 `pgdir_alloc_page` 分配物理页并拷贝文件数据（`p_filesz`）与清零剩余内存（`p_memsz - p_filesz`，包含 BSS 段）。
   - 调用 `mm_map` 建立 `[USTACKTOP - USTACKSIZE, USTACKTOP)` 用户栈 VMA，并为栈顶若干初始页调用 `pgdir_alloc_page` 分配并映射到用户态可读写页。
   - 设置 `current->mm = mm`、`current->cr3 = PADDR(mm->pgdir)` 并执行 `lsatp(mm->pgdir)` 刷新地址空间。
   - 清空 `struct trapframe *tf = current->tf`，设置 `tf->gpr.sp = USTACKTOP`、`tf->epc = elf->e_entry`、`tf->status` 清除 `SSTATUS_SPP`（确保返回 U-mode）并置位 `SSTATUS_SPIE`（使能返回后中断）。
8. `do_wait(pid, code_store)`：若 `code_store != NULL` 检查其属于当前进程用户空间且可写；在临界区内查找满足 `pid == 0`（任意子进程）或 `c->pid == pid` 的子进程：若无匹配子进程返回 `-E_BAD_PROC`；若找到且处于 `PROC_ZOMBIE`，则退出临界区、释放其内核栈和 `proc_struct`（通过 `unhash_proc`/`remove_links` 移除关系），将退出码写入 `*code_store` 并返回 0；若子进程尚未退出，则置 `current->state = PROC_SLEEPING`、`current->wait_state = WT_CHILD`，调用 `schedule()` 让出 CPU，被唤醒后重新扫描；若 `current->flags & PF_EXITING` 则退出。

### 4.3 功能模块三 · 用户进程复制

`do_fork` 依次检查进程数量上限、分配 PCB 和内核栈、调用 `copy_mm`，再由 `copy_thread` 在子进程内核栈顶建立 trapframe 和首调度现场。所有可能失败的初始化完成后，才分配 PID、登记哈希表和亲属链并唤醒子进程。中途失败按获取顺序的反向释放。

| 场景 | `copy_mm` 或页复制的行为 |
| --- | --- |
| 内核线程 | 当前 `mm=NULL`，沿用内核地址空间。 |
| `CLONE_VM` | 共用同一 `mm` 和页表，增加 `mm_count`。 |
| 用户 `fork()` | 分配新的 `mm` 和根页表，复制 VMA，调用 `dup_mmap_cow` 共享已映射数据页。 |
| 普通深拷贝接口 | `dup_mmap` 调用非共享的 `copy_range`，复制已有物理页并保留地址空洞。源页带 COW 时，新私有页恢复可写。 |

用户 fork 的 `stack=0` 表示继承原用户 `sp`。联调按 `SPP` 区分用户进程与内核线程，避免子进程以子内核栈地址作为用户栈。父进程通过系统调用返回子 PID。子 trapframe 的 `a0` 被设为 0，`epc` 继承已推进的值。父子从同一个用户虚拟地址继续执行，访问各自页表中的映射。

**提示词** 


[PROMPT]
实现并完善用户进程创建（`fork`）时的进程控制块创建、内核上下文复制以及用户虚拟地址空间和物理页表的完整复制链路。
改哪里：修改 `kern/process/proc.c` 中的 `do_fork` 与 `copy_mm`，`kern/mm/vmm.c` 中的 `dup_mmap`，以及 `kern/mm/pmm.c` 中的 `copy_range`。

1. 在 `do_fork` 中串联完整创建流程：分配 PCB -> 分配内核栈 -> 调用 `copy_mm` 处理地址空间（复制或共享） -> 调用 `copy_thread` 设置子进程上下文和 `trapframe`（保证子进程返回值为 0） -> 临界区内分配 PID、建立哈希与进程树关系（`set_links`） -> 唤醒子进程（`wakeup_proc`）并返回子进程 PID。
2. 在 `copy_mm` 中根据 `clone_flags & CLONE_VM` 区分路径：若共享地址空间则增加原 `mm` 引用计数直接复用；若非共享（普通 `fork`），则创建新 `mm_struct` 与新页目录，加锁父进程 `mm` 后调用 `dup_mmap` 复制全部 VMA 及页表映射，并释放锁。
3. 在 `dup_mmap` 中遍历父进程 `from->mmap_list` 中的所有 `vma_struct`，为子进程 `to` 创建对应权限与区间一致的新 `vma` 并插入 `to`，同时调用 `copy_range` 复制该区间内已映射的物理页面内容。
4. 在 `copy_range` 中按页遍历 `[start, end)`，查找父进程有效 PTE 对应的源物理页，当 `share == false` 时为子进程分配新物理页、拷贝源页全部内容并通过 `page_insert` 建立与原页面权限一致的新映射。

[RELY]
- 数据结构与全局变量：`current`、`proc_list`、`hash_list`、`struct proc_struct`、`struct mm_struct`、`struct vma_struct`、`struct trapframe`、`pte_t`、`pde_t`。
- 宏定义与常量：`CLONE_VM`、`PGSIZE`、`PTE_USER`、`PTE_V`、`E_NO_MEM`、`MAX_PROCESS`。
- 已有函数：`alloc_proc`、`setup_kstack`、`free_kstack`、`copy_thread`、`get_pid`、`set_links`、`hash_proc`、`wakeup_proc`、`mm_create`、`mm_destroy`、`setup_pgdir`、`put_pgdir`、`lock_mm`/`unlock_mm`、`find_vma`、`insert_vma_struct`、`get_pte`、`page_insert`、`page2kva`、`pte2page`、`alloc_page`、`free_page`、`memcpy`、`local_intr_save`/`local_intr_restore`。

[GUARANTEE]
必须实现或修改以下函数：
1. `int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)` (`kern/process/proc.c`)
2. `static int copy_mm(uint32_t clone_flags, struct proc_struct *proc)` (`kern/process/proc.c`)
3. `int dup_mmap(struct mm_struct *to, struct mm_struct *from)` (`kern/mm/vmm.c`)
4. `int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share)` (`kern/mm/pmm.c`)

[SPECIFICATION]
1. `do_fork(clone_flags, stack, tf)`：
   - 检查全局进程数上限（`< MAX_PROCESS`）。
   - 调用 `alloc_proc()` 分配 `proc`，设置 `proc->parent = current`，确保 `current->wait_state == 0`。
   - 调用 `setup_kstack(proc)` 分配内核栈；若失败跳转清理。
   - 调用 `copy_mm(clone_flags, proc)` 复制或共享内存空间；若失败跳转清理内核栈和 PCB。
   - 调用 `copy_thread(proc, stack, tf)` 复制 `trapframe` 并设置子进程返回值 `a0 = 0` 及调度上下文 `context.ra`/`context.sp`。
   - 在关中断临界区（`local_intr_save`/`local_intr_restore`）内：调用 `get_pid()` 分配唯一 PID，调用 `hash_proc(proc)` 加入哈希表，调用 `set_links(proc)` 接入 `proc_list` 和父子兄弟关系链（维护 `parent->cptr` 与 `nr_process++`）。
   - 调用 `wakeup_proc(proc)` 将子进程状态置为 `PROC_RUNNABLE`，返回 `proc->pid`。
2. `copy_mm(clone_flags, proc)`：
   - 获取 `struct mm_struct *oldmm = current->mm`；若 `oldmm == NULL`（内核线程），直接返回 0。
   - 若 `clone_flags & CLONE_VM`，执行 `mm_count_inc(oldmm)`，置 `proc->mm = oldmm`、`proc->cr3 = PADDR(oldmm->pgdir)` 后返回 0。
   - 否则创建 `mm = mm_create()` 和 `setup_pgdir(mm)`，调用 `lock_mm(oldmm)` 后调用 `dup_mmap(mm, oldmm)`，随后 `unlock_mm(oldmm)`；若复制失败则销毁 `mm` 与页目录返回 `-E_NO_MEM`；成功则设置 `proc->mm = mm`、`proc->cr3 = PADDR(mm->pgdir)` 并返回 0。
3. `dup_mmap(to, from)`：
   - 断言 `to != NULL && from != NULL`。
   - 顺序遍历 `from->mmap_list`（注意保持区间顺序不重叠），为每个 `vma` 分配 `nvma = vma_create(vma->vm_start, vma->vm_end, vma->vm_flags)`，插入 `to`（`insert_vma_struct(to, nvma)`）。
   - 调用 `copy_range(to->pgdir, from->pgdir, vma->vm_start, vma->vm_end, false)`（非 COW 模式下 `share = false`），若任一步骤失败则返回 `-E_NO_MEM`（由外层 `mm_destroy` 负责回收已建部分）。
4. `copy_range(to, from, start, end, share)`：
   - 断言 `start % PGSIZE == 0 && end % PGSIZE == 0`，且地址处于有效用户区间。
   - 按步长 `PGSIZE` 循环：通过 `get_pte(from, start, 0)` 获取源 PTE；若 `*ptep & PTE_V` 成立，提取原权限 `perm = (*ptep & PTE_USER)` 与原物理页 `page = pte2page(*ptep)`。
   - 分配新页 `npage = alloc_page()`（若失败返回 `-E_NO_MEM`），通过 `page2kva(page)` 与 `page2kva(npage)` 将源页 `PGSIZE` 字节完整 `memcpy` 到新页。
   - 调用 `page_insert(to, npage, start, perm)` 建立子进程页表映射（若失败需释放 `npage` 并返回 `-E_NO_MEM`）。

### 4.4 功能模块四 · 调度与进程生命周期

1. **主动让出与时钟调度。** `do_yield` 设置 `need_resched`。S 态时钟中断重设下一事件并请求调度。来自用户态的 Trap 在返回前读取该标志，`schedule` 从当前进程之后轮转查找 `PROC_RUNNABLE`，没有可运行进程时回到 idle。
2. **终止与唤醒。** `do_kill` 给目标设置 `PF_EXITING`，必要时唤醒睡眠进程。用户态返回路径检查退出标志并以 `-E_KILLED` 结束目标。等待中的进程被唤醒后也会检查该标志。
3. **退出与孤儿接管。** `do_exit` 切回内核页表，解除对用户 `mm` 的引用并在引用归零时释放。随后保存退出码、进入 `PROC_ZOMBIE`、唤醒正在等待的父进程，并将孤儿移交给 init。此时保留正在使用的内核栈和供父进程查询的 PCB。
4. **等待与最终回收。** `do_wait(0, ...)` 查找任意子进程，正 PID 则仅查找指定子进程。检查和进入 `WT_CHILD` 睡眠在同一关中断区间，唤醒后重新检查。若找到僵尸子进程，先写回退出码，再移除哈希表和进程链节点，释放子进程的内核栈和 PCB。写回失败时保留该子进程供后续等待。

**提示词** 

[PROMPT]
完善内核中进程退出（`do_exit`）、主动让出 CPU（`do_yield`）和强制终止指定进程（`do_kill`）的核心进程控制逻辑，使其与 `do_wait` 及调度器形成完整闭环。
改哪里：修改 `kern/process/proc.c` 中的 `do_exit`、`do_yield` 和 `do_kill`。
怎么改：
1. 在 `do_exit` 中先拒绝 `idleproc` 和 `initproc` 退出；若当前进程拥有用户 `mm_struct`，先切换回 `boot_pgdir` 并释放其用户空间和页表；随后在关中断临界区内将状态转为 `PROC_ZOMBIE`、保存退出码、唤醒等待中的父进程（若父进程 `wait_state == WT_CHILD`），并将其所有子进程过继给 `initproc`（若过继的僵尸子进程需要回收则同时唤醒 `initproc`）；最后调用 `schedule()` 永不返回。
2. 在 `do_yield` 中设置 `current->need_resched = 1`，触发调度器在适当时机重新调度。
3. 在 `do_kill` 中根据 `pid` 查找目标进程，若存在则将其 `flags` 置上 `PF_EXITING`，若目标进程正在可中断等待（`wait_state & WT_INTERRUPTED`）则调用 `wakeup_proc` 唤醒它，使其进入退出路径。

[RELY]
- 数据结构与全局变量：`current`、`initproc`、`idleproc`、`boot_cr3`/`boot_pgdir`、`struct proc_struct`、`struct mm_struct`。
- 宏定义与状态标志：`PROC_ZOMBIE`、`PROC_SLEEPING`、`WT_CHILD`、`WT_INTERRUPTED`、`PF_EXITING`、`E_INVAL`。
- 已有函数：`find_proc`、`schedule`、`wakeup_proc`、`lsatp`/`lcr3`、`exit_mmap`、`put_pgdir`、`mm_destroy`、`mm_count_dec`、`local_intr_save`/`local_intr_restore`、`panic`。

[GUARANTEE]
必须实现或修改以下函数（均位于 `kern/process/proc.c`）：
1. `int do_exit(int error_code)`
2. `int do_yield(void)`
3. `int do_kill(int pid)`

[SPECIFICATION]
1. `do_exit(int error_code)`：
   - 若 `current == idleproc` 或 `current == initproc`，立即 `panic` 拒绝退出。
   - 检查 `struct mm_struct *mm = current->mm`：若 `mm != NULL`，先执行 `lsatp(boot_cr3)` 切回内核页目录；当 `mm_count_dec(mm) == 0` 时依次调用 `exit_mmap(mm)`、`put_pgdir(mm)`、`mm_destroy(mm)` 彻底释放用户地址空间；置 `current->mm = NULL`。
   - 设置 `current->state = PROC_ZOMBIE`、`current->exit_code = error_code`。
   - 在 `local_intr_save`/`local_intr_restore` 临界区内：
     - 检查父进程 `proc = current->parent`，若 `proc->wait_state == WT_CHILD`，调用 `wakeup_proc(proc)` 唤醒父进程。
     - 遍历 `current->cptr` 链表中所有子进程，将它们的 `parent` 指针重新指向 `initproc` 并插入 `initproc->cptr` 链表头部（维护 `yptr`/`optr` 双向指针）；若其中存在处于 `PROC_ZOMBIE` 的子进程且 `initproc->wait_state == WT_CHILD`，调用 `wakeup_proc(initproc)`。
   - 调用 `schedule()` 切换至其他进程，函数末尾可加 `panic("do_exit will not return!!\n")`。
2. `do_yield(void)`：
   - 设置 `current->need_resched = 1`；返回 0（由 trap 返回路径或调度检查点触发 `schedule()`）。
3. `do_kill(int pid)`：
   - 调用 `find_proc(pid)` 查找进程 `proc`；若未找到返回 `-E_INVAL`。
   - 若 `proc != NULL`，设置 `proc->flags |= PF_EXITING`；若 `proc->wait_state & WT_INTERRUPTED`，调用 `wakeup_proc(proc)` 唤醒目标进程以便其在系统调用返回或异常路径检测 `PF_EXITING` 后执行 `do_exit`；返回 0。

### 4.5 Challenge · 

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


单个页面的状态转换
![单个页面的状态转换](images/cow.png)

写入处理流程
![写入处理流程](images/cow2.png)

详见
[challenge过程](challenge实验过程.md)


#### 提示词

[PROMPT]
在 ucore 中实现写时复制（Copy on Write, COW）机制，支持父子进程在 `fork` 时以只读方式共享物理页面并在写入触发缺页异常时按需拷贝；参考 Dirty COW 漏洞（dirtycow.ninja）分析并模拟并发竞态漏洞与修复方案；提供完整实现代码、测试用例以及包含有限状态自动机（FSM）说明的设计报告。

1. `kern/mm/vmm.c`：`dup_mmap` 与 `do_pgfault`。
2. `kern/mm/pmm.c`：`copy_range`。
3. `kern/mm/mmu.h` / `kern/mm/memlayout.h`：按需定义软件 COW PTE 标志位（可选，或结合 `PTE_W` 与 `vma->vm_flags` 判断）。
4. `kern/trap/trap.c`：确保 `exception_handler` 将 `CAUSE_STORE_PAGE_FAULT` / `CAUSE_LOAD_PAGE_FAULT` 等缺页异常正确转交给 `pgfault_handler` -> `do_pgfault`。
5. `user/`：新增 COW 功能测试程序及 Dirty COW 竞态模拟测试程序。

1. 开启 `fork` 共享：`dup_mmap` 调用 `copy_range` 时将 `share` 设为 `true`。
2. `copy_range`（`share == true`）：不再立即分配新页和拷贝，而是去除源页和目标页 PTE 的写权限（清除 `PTE_W`，可选设置 `PTE_COW` 软件保留位），通过 `page_insert` 将同一物理页映射到子进程并重插/更新父进程页表（增加 `page_ref`），同时刷新父进程 TLB（`tlb_invalidate`）。
3. `do_pgfault` 写时复制处理：当发生写缺页且对应 `vma` 存在且具备 `VM_WRITE` 权限、而当前物理页 PTE 有效但不可写（属于 COW 页）时：
   - 加锁 `mm->mm_lock`（或适当同步保护）防止并发竞态；
   - 若物理页引用计数 `page_ref(page) > 1`：分配新物理页 `npage`，拷贝原页内容，以包含 `PTE_W` 的完整用户权限调用 `page_insert(mm->pgdir, npage, addr, perm)` 替换映射（自动递减原页引用计数）并刷新 TLB；
   - 若 `page_ref(page) == 1`：说明当前进程已独占该物理页，直接恢复该 PTE 的 `PTE_W`（清除 `PTE_COW`）并刷新 TLB，无需拷贝。
4. Dirty COW 模拟与修复：
   - 模拟方案：演示当“检查只读/COW 状态并拷贝新页”与“另一个执行流/内核路径（如模拟并发线程或无锁时的 `madvise(MADV_DONTNEED)` / 页表撤销与缺页重入）”之间缺少原子性或未加 `mm_lock` 保护时，如何导致越权修改原本共享的只读物理页（Dirty COW 现象）。
   - 修复方案：利用 `lock_mm`/`unlock_mm` 或细粒度页表锁确保检查、拷贝、页表项更新与 TLB 刷新在临界区内原子完成，或在重新映射前二次校验 `vma` 权限与页引用状态。
5. 编写用户态测试用例及设计报告（含 COW 页面状态与进程访问的有限状态自动机 FSM 说明）。

[RELY]
- 数据结构与全局变量：`struct mm_struct`、`struct vma_struct`、`struct Page`、`pte_t`、`pde_t`、`struct trapframe`。
- 宏定义与常量：`PTE_V`、`PTE_R`、`PTE_W`、`PTE_X`、`PTE_U`、`PTE_USER`、`VM_READ`、`VM_WRITE`、`VM_EXEC`、`PGSIZE`、`CAUSE_STORE_PAGE_FAULT`、`CAUSE_LOAD_PAGE_FAULT`、`CAUSE_FETCH_PAGE_FAULT`。
- 已有函数：`get_pte`、`page_insert`、`page_remove`、`alloc_page`、`free_page`、`page2kva`、`pte2page`、`page_ref`、`tlb_invalidate`、`find_vma`、`lock_mm`/`unlock_mm`、`do_pgfault`、`print_trapframe`。

[GUARANTEE]
必须交付以下内容：
1. 内核核心代码修改：
   - `int dup_mmap(struct mm_struct *to, struct mm_struct *from)` (`kern/mm/vmm.c`)
   - `int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share)` (`kern/mm/pmm.c`)
   - `int do_pgfault(struct mm_struct *mm, uint32_t error_code, uintptr_t addr)` (`kern/mm/vmm.c`)
   - `void exception_handler(struct trapframe *tf)` / `pgfault_handler` (`kern/trap/trap.c`，保证写缺页正确分派给 `do_pgfault`)
2. Dirty COW 模拟代码与修复补丁（可在用户态/内核测试路径中演示复现与修复对比）。
3. 用户态测试程序（如 `user/cowtest.c`、`user/dirtycow_test.c`）。
4. 设计报告（Markdown 文档，包含设计思路、Dirty COW 原理分析与修复、测试结果及 COW 有限状态自动机说明）。

[SPECIFICATION]
1. `dup_mmap(to, from)`：保持对 VMA 链表顺序与权限的复制，调用 `copy_range(to->pgdir, from->pgdir, vma->vm_start, vma->vm_end, true)` 启用 COW 共享映射。
2. `copy_range(to, from, start, end, share)`：
   - 当 `share == true` 时：获取父进程有效 PTE 后，若该页具有写权限（或属于可写 VMA），计算共享只读权限 `perm = (*ptep & PTE_USER) & ~PTE_W`（若使用软件位可同时置 `PTE_COW`）；先调用 `page_insert(from, page, start, perm)`（或直接修改 `*ptep` 并调用 `tlb_invalidate(from, start)`）使父进程降权为只读，再调用 `page_insert(to, page, start, perm)` 将同一物理页映射给子进程，确保 `page_ref(page)` 正确递增且父子双方均已刷新 TLB。
   - 保持 `share == false` 分支的常规深拷贝逻辑不变。
3. `do_pgfault(mm, error_code, addr)`：
   - 根据 `find_vma(mm, addr)` 检查地址合法性；若为写异常（如 `CAUSE_STORE_PAGE_FAULT`）且 `!(vma->vm_flags & VM_WRITE)`，拒绝访问并返回错误。
   - 若查得 `*ptep` 存在（`*ptep & PTE_V`）且原本不可写（`!(*ptep & PTE_W)`）但 `vma->vm_flags & VM_WRITE` 成立（即 COW 触发）：
     - 持锁保护临界区，获取 `struct Page *page = pte2page(*ptep)`。
     - 若 `page_ref(page) > 1`：调用 `alloc_page()` 分配 `npage`，`memcpy` 原页内容到 `npage`，以 `perm = (*ptep & PTE_USER) | PTE_W`（清除 `PTE_COW`）调用 `page_insert(mm->pgdir, npage, la, perm)` 完成映射替换和旧页引用递减。
     - 若 `page_ref(page) == 1`：直接赋予 `*ptep |= PTE_W`（清除 `PTE_COW`）并执行 `tlb_invalidate(mm->pgdir, la)`。
   - 返回 0 表示缺页修复成功；异常返回后 CPU 重新执行引发缺页的写指令。
4. Dirty COW 模拟与修复：
   - 构造能够暴露“检查与写入/替换之间非原子”竞态的测试场景（例如并发线程 `CLONE_VM` 或双执行流交错触发写缺页与页表丢弃/只读页复写），给出触发越权写入的现象说明，并展示在加锁与二次校验修复后的正确隔离结果。
5. 测试用例与设计报告：
   - 测试用例需覆盖：单级 `fork` 父子各自写后数据隔离、多级连续 `fork`（爷-父-子）引用计数递减至 1 时的原地赋权、只读代码段（无 `VM_WRITE`）非法写入仍触发异常杀进程、Dirty COW 模拟与修复验证。
   - 设计报告必须包含**有限状态自动机（FSM）**：明确定义物理页/PTE 的状态集合（如 `Unmapped`、`Private-Writable (ref=1)`、`Shared-RO/COW (ref>=2)`、`Shared-RO/COW-LastRef (ref=1, RO)`、`Fault-Copying` 等）、状态转移触发事件（`fork`、`read`、`write(PageFault)`、`exit/unmap`），并附状态转移表或状态转移图以及关键边界条件分析。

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
### challenge2
编译时加载到内存
随后执行 execve 时装入用户地址空间

系统启动后，`init_main()` 创建 user_main()

于是 user_main() 执行：
KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);

随后进入：
kernel_execve
    -> do_execve
        -> load_icode
            -> 创建 mm
            -> 建立用户页表
            -> 为 ELF 段分配用户页
            -> 将代码和数据复制到用户页
            -> 设置用户 sp、epc、sstatus
        -> forkrets
        -> sret
        -> 进入 exit 用户程序

与常用操作系统的区别:

常用操作系统一般是：
shell 启动程序
    -> execve("program", ...)
    -> 文件系统查找 program
    -> 从磁盘读取 ELF
    -> 建立用户地址空间
    -> 加载或按需映射代码页
    -> 进入用户态

而当前 uCore 实验是：
编译时把用户 ELF 嵌入内核
    -> 内核通过链接器符号找到 ELF
    -> exec 时直接使用内存中的 ELF
    -> 建立用户地址空间
    -> 进入用户态

原因:

因为当前实验重点是：
- 进程创建；
- 地址空间建立；
- 页表管理；
- fork/COW；
- 用户态与内核态切换；
并不是实现完整的文件系统和程序装载器。

将用户程序静态嵌入内核可以：
1. 避免依赖文件系统；
2. 简化 execve 的实现；
3. 让测试环境更加确定；
4. 方便通过 make build-exit、`make build-module3` 切换测试程序；
5. 让实验集中考察虚拟内存和进程机制。

## 五、测试与验证

### 5.1 编译、启动与复现

在课程环境的 `OS/lab5/code` 目录运行以下命令

~~~bash

make grade
~~~

本地调试可直接用 QEMU 启动默认用户程序 `hello`，以单独检查串口输出。

~~~bash
make build-hello
~~~

![make qemu结果](images/makeqemu.png)

### 5.2 `make grade` 评分

![make grade 130/130](images/grade.png)

### 5.3 模块回归与附加验证

| 检查 | 结果 |
| --- | --- |
| 模块二 5 组回归 | `internals`、`hello`、`yield`、`pgdir`、`module2` 均通过。覆盖 ELF 拒绝、分配失败、写回退出码与回收、真实 exec 替换。 [模块二日志](logs/module2-cow-regression/) |
| 模块三 8 组回归 | `internals`、`module3`、`forktest`、`forktree`、`exit`、`badarg`、`spin`、`waitkill` 均通过。每组都有 `init check memory pass.`。 [模块三日志](logs/module3-qemu411/) |
| 分配失败和 COW | 普通复制与 COW 复制分别限制为 0–7 个空闲物理页，`do_fork` 测试使用 0–12 页预算。检查失败回滚、COW 引用为 1 时复用、写缺页分配失败和跨页写回拒绝。 [内核自测日志](logs/module3-qemu411/internals-qemu.log) |
| 非法访存附加运行 | `faultread`、`faultreadkernel`、`testbss` 分别单独运行，串口均确认用户进程退出后通过内存回收检查。 [faultread](logs/cow-grade/faultread-qemu.log) · [faultreadkernel](logs/cow-grade/faultreadkernel-qemu.log) · [testbss](logs/cow-grade/testbss-qemu.log) |
| 双 GDB | 历史调试记录核对了 U 态 `ecall` 委派、来宾 `do_fork` 的 `epc`、父子不同的 `a0` 和程序正常结束。 [日志目录](logs/dual-gdb/) |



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

### 6.3 Bug 与解决过程

| 问题 | 定位与处理 |
| --- | --- |
| fork 后用户栈异常 | 对照 `copy_thread`、`RESTORE_ALL` 和 guest 的 `sp`，分别修正零栈参数继承和 x2 恢复。 |
| COW 首次写入或状态写回失败 | 将 Trap 的 `tval` 接到 COW 处理，合法写入保留 `epc`。退出码写入前逐页确认可写并处理 COW，用跨页测试检查无部分写入。 |
| 进程树压力测试后空闲页数异常 | 检查 PMM 空闲链表插入和 SLOB 的整页回收。修正链表插入后继续遍历的问题，并区分 SLOB 扩容和常规释放，避免刚加入的整页被立即收回。 |
| `spin` 无法继续 | 通过串口定位到子进程忙循环，令每次时钟中断请求调度，父进程恢复后可执行 `kill` 和 `wait`。 |
| 评分无串口和宿主 GDB 参数被优化 | 当时用 `-kernel` 和串口匹配进行本地调试。双调试切换到异常分发函数和返回 helper，再用来宾 trapframe 核对 CSR 状态。 |

[实现过程中的排错记录](module3.md#bug-与排查过程)

### 6.4 小组协作说明

模块一的 Trap 返回路径供模块二首次进入 U 态和模块三子进程首次运行使用。模块二在装载时确定用户页地址与权限，模块三据此复制 VMA、共享物理页和处理写缺页。模块四利用父子关系在退出与等待之间传递状态，退出码写回也经过模块三的 COW 检查。

---

## 附录 · 报告相关文件

| 附件 | 内容 |
| --- | --- |
| [`prompt.md`](prompt.md) | 各模块规格、提问示例和实际问题记录。 |
| [`module3.md`](module3.md) | 用户进程复制、COW 状态及失败回滚的实验记录。 |
| [images/](images/) | 启动、评分及双 GDB 的日志节选图。 |
| [logs/](logs/) | 评分、模块回归及双 GDB 的完整日志。 |
