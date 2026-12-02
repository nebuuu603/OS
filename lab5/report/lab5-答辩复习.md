# Lab5 用户程序答辩复习

代码依据为仓库 `OS/lab5/code`，在基准提交 `ba423ae` 的基础上纳入 COW 写缺页实现。实验问题来自《riscv64-ucore 操作系统实验指导书》的 Lab5 合并版。小组中成员 A 负责模块一和四，成员 B 负责模块二，成员 C 负责模块三。以下用第一人称准备成员 C 的陈述，其他模块用于说明上下游是怎样连起来的。 [实验指导书](http://oslab.mobisys.top/lab2026/_book/lab5/) · [成员 B 说明](../MEMBER_B.md) · [成员 C 说明](../MEMBER_C.md)

## 复习路线

| 可用时间 | 建议顺序 |
| --- | --- |
| 10 分钟 | 第 1 节速查 → 第 6 节四个函数 → 第 7 节 COW → 第 11 节口述题 |
| 30 分钟 | 加看第 2–5 节的启动、trap、ELF → 第 8 节退出与调度 → 第 9 节测试 |
| 准备现场演示 | 第 10 节分别练 QEMU 验证、用户态 `ecall` 断点和 `sret` 断点 |

## 1. 开场陈述与速查

### 30 秒版

> Lab4 已经能建立并切换内核线程，Lab5 加上了用户地址空间和系统调用，用户程序现在能在 U 态运行。我负责模块三。`fork()` 为子进程准备独立 PCB、内核栈、现场和用户页表。父进程拿到子 PID，子进程在同一条 `ecall` 的下一条指令继续，看到返回值 0。现在默认通过 COW 共享物理页，发生写缺页后建立私有可写映射并重试原指令。WSL 的 QEMU 测试覆盖了内存隔离、嵌套 fork、失败回滚和资源回收。

### 两分钟版

> 从用户库开始，`fork()` 把系统调用号 2 放进 `a0` 并执行 `ecall`。陷阱入口换到当前进程的内核栈并保存 trapframe，异常处理先推进 `epc`，然后 `sys_fork` 调用 `do_fork(0, 0, current->tf)`。
>
> `do_fork` 检查进程数，创建 PCB 和内核栈，再由 `copy_mm` 决定地址空间怎么处理。没有用户 mm 的内核线程继续使用内核页表。有 `CLONE_VM` 标志的调用共享同一个 mm，并增加 mm 引用。用户 fork 通过 `dup_mmap_cow` 创建独立 VMA 和页表，调用 `copy_range` 建立共享映射。未映射的栈保护页保留为空洞。
>
> `copy_thread` 把现场放到子进程自己的内核栈，把子现场中的 `a0` 设成 0，并继承父进程的用户 `sp`。登记完 PID、哈希表、进程表和亲属关系以后，子进程才变为可调度。父进程通过 syscall 分发拿到子 PID，子进程通过 `forkret → forkrets → __trapret → sret` 恢复自己的现场。
>
> COW 先完成全部 VMA 和目标页表分配，再把父子原可写页设置成只读并打 COW 标记，同时更新物理页引用、失效父映射的 TLB。发生写缺页时，多个映射共享同一页就复制，只有一个映射就直接恢复可写。两者都保留 `epc`，回到用户态重试原指令。`waitpid` 写回退出码也走 COW 权限检查。

### 数字、字段和入口

| 考点 | 当前仓库中的值或含义 |
| --- | --- |
| RISC-V 特权级 | M 态运行 OpenSBI，S 态运行 ucore，U 态运行用户程序 |
| 用户 `ecall` | `scause=8`，指令长度 4 字节，处理时令 `tf->epc += 4` |
| 系统调用约定 | `a0` 传编号，`a1`–`a5` 传参数，恢复现场时 `a0` 带回结果 |
| `sstatus.SPP` | trap 时记录来源特权级，`sret` 时决定返回 U 态（0）或 S 态（1） |
| trapframe | 32 个通用寄存器槽，加 `status/epc/tval/cause` 四个槽，共 36 × 8 = 288 字节 |
| `context` | `ra`、`sp`、`s0`–`s11` 共 14 个寄存器 |
| 页大小与内核栈 | 4 KiB 页，内核栈 2 页，共 8 KiB |
| 用户程序链接范围 | `UTEXT=0x00800000`，`tools/user.ld` 从 `0x800020` 布置程序，实际入口看 ELF `e_entry` |
| 用户映射范围 | `[0x00200000, 0x80000000)`，`USTACKTOP=0x80000000` |
| 用户栈 | VMA 共 256 页，最低 1 页不映射，分配 255 页，初始 sp 为栈顶 |
| 特殊 PID | idle 为 0，init 为 1，常规启动首个用户进程为 2 |
| 进程数量与 PID | `MAX_PROCESS=4096`，`MAX_PID=8192`，普通 PID 范围 `[1, MAX_PID)` |
| 当前 COW 标记 | `PTE_COW=0x100` 是 Sv39 PTE 的软件位，`CLONE_VM=0x100` 属于另一组标志，含义独立 |

### 源码地图

| 老师让你指出什么 | 去哪里找 |
| --- | --- |
| 什么时候有第一个用户进程 | [`kern_init`](../code/kern/init/init.c#L19)，[`proc_init`](../code/kern/process/proc.c#L933)，[`init_main`](../code/kern/process/proc.c#L904)，[`kernel_execve`](../code/kern/process/proc.c#L875) |
| trap 如何切栈和返回 | [`SAVE_ALL` / `RESTORE_ALL` / `forkrets`](../code/kern/trap/trapentry.S)，[`exception_handler`](../code/kern/trap/trap.c#L176) |
| 系统调用编号和分发 | [`libs/unistd.h`](../code/libs/unistd.h)，[`user/libs/syscall.c`](../code/user/libs/syscall.c)，[`kern/syscall/syscall.c`](../code/kern/syscall/syscall.c) |
| ELF 和进程映像 | [`load_icode`](../code/kern/process/proc.c#L392)，[`do_execve`](../code/kern/process/proc.c#L556)，[`tools/user.ld`](../code/tools/user.ld) |
| fork 四个主函数 | [`do_fork`](../code/kern/process/proc.c#L706)，[`copy_mm`](../code/kern/process/proc.c#L347)，[`dup_mmap`](../code/kern/mm/vmm.c#L241)，[`copy_range`](../code/kern/mm/pmm.c#L438) |
| 子进程的零返回值和用户栈 | [`copy_thread`](../code/kern/process/proc.c#L687) |
| 退出、等待和让出 CPU | [`do_exit`](../code/kern/process/proc.c#L762)，[`do_wait`](../code/kern/process/proc.c#L626)，[`schedule`](../code/kern/schedule/sched.c) |
| COW 和故障注入证据 | [`dup_mmap_cow`](../code/kern/mm/vmm.c#L246)，[`test_module3.c`](../code/tools/test_module3.c)，[内核自检日志](../validation/module3-final/internals-qemu.log) |

## 2. 实验主线与进程结构

```mermaid
flowchart TD
    A[OpenSBI 进入 S 态内核] --> B[kern_init 初始化 PMM VMM trap 和进程表]
    B --> C[idle PID 0 创建 init PID 1]
    C --> D[init 创建过渡线程 user_main]
    D --> E[kernel_execve 装载 ELF 并构造现场]
    E --> F[forkrets 与 sret 首次进入 U 态]
    F --> G[用户程序发出 ecall]
    G --> H[trap 和 syscall 处理请求]
    H -->|常规返回| F
    H -->|fork| I[建立子进程并调度]
    I -->|恢复子现场| F
    H -->|exit| J[释放 mm 并进入 ZOMBIE]
    J --> K[父进程或 init 通过 wait 回收]
```

### Lab2、Lab3、Lab4 分别给 Lab5 提供什么

- Lab2 的物理页和 Sv39 页表接口使 `load_icode` 能把实际物理页映射到 ELF 指定的用户虚拟地址，也使 fork 可以遍历父 PTE 并建立子 PTE。
- Lab3 的 trap 入口和返回保存现场。Lab5 扩展为 U/S 双向返回，增加用户栈与内核栈切换以及用户 `ecall` 分发。
- Lab4 的 PCB、内核栈、`switch_to`、PID 和调度器仍然使用。Lab5 让 PCB 持有用户 mm，增加用户进程之间的复制、退出和等待关系。

### PCB、context 与 trapframe

| 项目 | 保存内容 | 谁使用 |
| --- | --- | --- |
| `proc_struct` | PID、状态、内核栈、mm、页表根、亲属指针、退出码、调度标志等 | 进程管理与调度 |
| `context` | 内核 C 调用恢复点和调用约定要求保留的寄存器 | `switch.S` 的 `switch_to` |
| `trapframe` | trap 前的整数寄存器、返回 PC、特权状态、异常原因及附加值 | `trapentry.S`、`syscall`、`load_icode`、`copy_thread` |
| `mm_struct` | VMA 链表、最近访问 VMA 缓存、页表根、共享计数和锁 | 地址空间管理 |
| `vma_struct` | 半开区间 `[vm_start, vm_end)` 与 VM 权限 | ELF 装载、用户地址检查、复制与回收 |
| `Page` | 物理页描述符，包含引用数和分配器相关元数据 | 物理内存分配、页表映射与解除映射 |

### Sv39 查表与权限速记

对于 4 KiB 页，VA 低 12 位是页内偏移，其上三个 9 位字段依次索引最低级页表、中间级页表和根页表，每张页表有 512 项。由根走到叶时，`satp` 给出根页表的物理页号，非叶子 PTE 提供下一级页表地址，叶子 PTE 则将 VA 映射到物理页。4 KiB、2 MiB、1 GiB 分别对应三个级别上合法的叶子项。当前用户页使用 4 KiB 页。中间项由 `ptd_create` 构造，作为指针使用时保留 V 位，并清 R/W/X/U/A/D。 [Sv39 常量](../code/kern/mm/mmu.h) · [get_pte](../code/kern/mm/pmm.c#L280)

答辩可手算 `0x800020`。根索引为 0，中间索引为 4，末级索引为 0，页内偏移为 `0x20`。父子进程看到相同 VA，因此四项索引相同。两者写入 `satp` 的根页号不同，普通 fork 最终找到不同的物理数据页。R/W/X/U 控制读取、写入、取指和用户访问，V 表示有效，A/D 记录访问或写入状态，软件位用于 `PTE_COW`。 [位定义与转换](../code/kern/mm/mmu.h)

`context.sp` 属于内核调度上下文，`tf->gpr.sp` 属于即将由 trap 返回恢复的执行环境。子进程第一次获得 CPU 时，`context.ra` 指向 `forkret`，`context.sp` 指向子进程内核栈上的 trapframe。等 `RESTORE_ALL` 执行最后一次 `LOAD x2`，才把 `tf->gpr.sp` 送到 CPU 的 `sp`。

```text
高地址       proc->kstack + KSTACKSIZE
             ┌────────────────────┐
             │ trapframe，288 B   │  tf 指向起始位置
             ├────────────────────┤
             │ 内核调用栈向低地址增长 │
低地址       └────────────────────┘  proc->kstack

另外的用户虚拟地址区间
0x80000000   用户栈顶，初始 U 态 sp
             255 个可写栈页，向低地址增长
0x7ff00000   最低页为未映射保护页
```

### 三种查找关系

`proc_list` 支持调度器遍历和 PID 冲突检查。PID 哈希桶支持 `find_proc(pid)`。亲属链让 `wait` 遍历当前父进程的孩子。`parent` 指父进程，`cptr` 指最近加入的子进程，`optr` 指更早加入的兄弟，`yptr` 指更新的兄弟。`set_links` 把新孩子挂到 `parent->cptr`，并维护兄弟反向指针。idle 使用启动栈，作为调度兜底，在 `proc_list` 外单独处理。 [进程结构](../code/kern/process/proc.h) · [进程管理](../code/kern/process/proc.c) · [调度器](../code/kern/schedule/sched.c)

## 3. 模块一的系统调用链

### 从 C 函数到 `ecall`

以 `waitpid(pid, &code)` 为例，用户库在 `a0` 放 `SYS_wait=3`，`a1` 放 PID，`a2` 放用户虚拟地址 `&code`。CPU 执行 `ecall` 后进入 `stvec` 指向的 `__alltraps`。硬件保存异常 PC、原因和特权状态等 CSR，汇编负责切栈和把通用寄存器写到内核栈。

`trap()` 临时把 `current->tf` 指向本次 trap 栈帧，便于内核分发读取参数。`exception_handler` 在 `CAUSE_USER_ECALL` 分支里先将 `tf->epc` 加 4。`syscall()` 从 `a0` 读取编号，从 `a1`–`a5` 读取参数并按表调用处理函数，最后把结果写回 `tf->gpr.a0`。编号越界和空表项都返回 `-E_INVAL`。`__trapret` 从栈帧恢复寄存器，`sret` 令 PC 取 `sepc`，恢复后用户态读到的是已经改写的 `a0`。 [trap C 入口](../code/kern/trap/trap.c) · [内核分发](../code/kern/syscall/syscall.c)

| 编号 | 请求 | 内核行为 |
| --- | --- | --- |
| 1 | `exit` | `do_exit(code)`，由调度器切走 |
| 2 | `fork` | `do_fork(0, 0, current->tf)` |
| 3 | `wait` | 检查退出码用户指针，再 `do_wait(pid, store)` |
| 4 | `exec` | 调用 `do_execve(name, len, binary, size)`，本实验直接传内存中的 ELF 数据 |
| 10 | `yield` | 置当前进程的 `need_resched` |
| 12 | `kill` | 标记目标进程退出，必要时唤醒 |
| 18 | `getpid` | 读取 `current->pid` |
| 30 | `putc` | `cons_putc` 输出一个字符，用户 `cprintf` 在用户态格式化后逐字符请求 |
| 31 | `pgdir` | `print_pgdir()` 输出映射信息 |

`libs/unistd.h` 还给 `SYS_clone` 等常量预留了编号。可用性取决于内核分发表有无对应处理函数。仓库内核支持 `SYS_exec`，已有用户态 exec 测试使用自己的调用封装。 [编号表](../code/libs/unistd.h) · [用户 exec 测试](../code/user/module2.c)

### 指针检查的实际边界

`user_mem_check(mm, addr, len, write)` 先检查区间是否在 `USERBASE` 与 `USERTOP` 之间，再遍历覆盖区间的 VMA、检查读或写标志。写栈区时还拒绝最低保护页。`mm == NULL` 时检查内核虚拟地址范围。这个函数按 VMA 检查，没有逐个验证实际 PTE 是否 present 和可写。`SSTATUS_SUM` 允许 S 态对 U 页进行符合 PTE 权限的数据访问。COW 接入后，逻辑可写的 VMA 可能对应硬件只读 PTE，内核 `copy_to_user` 和 `do_wait` 写退出码都要纳入写保护处理。 [VMA 与指针检查](../code/kern/mm/vmm.c#L375) · [do_wait](../code/kern/process/proc.c#L626)

## 4. trap 双向切栈与 `sret`

### 六个 CSR 和两个控制位

| 寄存器或位 | 答辩解释 |
| --- | --- |
| `stvec` | S 态 trap 入口，`idt_init` 指到 `__alltraps` |
| `sepc` | 返回 PC，初始装载取 ELF 入口，用户 `ecall` 处理后取下一条指令 |
| `scause` | 最高位区分中断与异常，其余位给出编号 |
| `stval` | 异常附加信息，访存异常可能提供故障虚拟地址，保存到 `tf->tval` |
| `sscratch` | U 态运行时保存内核栈顶，S 态执行内核代码时通常为 0 |
| `sstatus` | 存放 `SPP`、`SPIE`、`SIE`、`SUM` 等状态位 |
| `SPP` | trap 进入时记录上一特权级，执行 `sret` 时作为返回特权级 |
| `SPIE` / `SIE` | trap 进入时原 `SIE` 保存到 `SPIE`，`SIE` 清零。`sret` 将 `SPIE` 复制到 `SIE`，并重置相应保存状态 |

### 手算一次 `csrrw sp, sscratch, sp`

| 时刻 | U → S 路径 | S → S 路径 |
| --- | --- | --- |
| 执行交换前 | `sp=用户栈指针`，`sscratch=内核栈顶` | `sp=当前内核栈指针`，`sscratch=0` |
| 交换后 | `sp=内核栈顶`，`sscratch=旧用户 sp` | `sp=0`，`sscratch=旧内核 sp` |
| `bnez sp` 后 | 直接在内核栈下方开辟 288 B | 先 `csrr sp, sscratch` 找回内核 sp，再开辟 288 B |
| 保存旧 `sp` | `csrrw s0, sscratch, x0` 保存旧 U 态 sp 到 x2 槽，同时清零 `sscratch` | 同一指令保存旧 S 态 sp，同时清零 `sscratch` |
| 恢复准备 | `SPP=0` 时把 `tf+288` 写入 `sscratch`，为下一次 U → S 留下栈顶 | `SPP=1` 时将 `sscratch` 清零 |
| 执行 `sret` 前 | 最后一条寄存器 load 从 x2 槽恢复用户 sp | 最后从同一槽恢复原内核 sp |

`sp` 必须最后恢复，因为前面的 `LOAD` 都用它作为栈帧基址。`s0`/`s1` 用于准备 CSR 时，现场中的旧值已经保存，汇编随后也会把它们恢复。出于同一约定，`forkrets(tf)` 可以用传入的 `a0` 设置 `sp=tf`，直接跳到 `__trapret`。 [trapentry.S](../code/kern/trap/trapentry.S) · [trapframe 定义](../code/kern/trap/trap.h)

## 5. 模块二的装载与第一次进入用户态

### 从 boot 到用户 `main`

```text
kern_init → proc_init → 创建 idle，kernel_thread(init_main)
→ cpu_idle → schedule → init_main → kernel_thread(user_main)
→ user_main → KERNEL_EXECVE(hello) 或构建时选择的 TEST
→ kernel_execve → do_execve → load_icode
→ forkrets → __trapret → sret → ELF e_entry（_start）
→ umain → main → exit(main 的返回值)
```

`kernel_thread` 构造 S 态现场，`s0` 放线程入口函数，`s1` 放参数，`epc` 指向 `kernel_thread_entry`。该汇编将 `s1` 移到 `a0`，通过 `jalr s0` 执行线程函数，函数返回时进入 `do_exit`。过渡线程 `user_main` 走 `kernel_execve`，装载后显式调用 `forkrets`，直接复用异常返回。运行成功后原过渡线程的 PID 和 PCB 延续。手册讨论用 `ebreak` 人造异常的思路，当前实现用现成 trapframe 和直接跳转。 [线程入口](../code/kern/process/entry.S) · [启动入口](../code/kern/process/proc.c#L875) · [用户 _start](../code/user/libs/initcode.S) · [umain](../code/user/libs/umain.c)

### “预加载”要分清三个时间点

| 时间点 | 当前实验发生的事 |
| --- | --- |
| 构建时 | 用 `tools/user.ld` 把每个用户程序链接成 `obj/__user_<程序>.out` ELF。`Makefile` 用 `ld --format=binary` 把用户 ELF 作为字节数据传入内核链接，启动宏引用 `_binary_..._start` 与 `_size`。最终镜像中保留链接所需的内容，`--gc-sections` 可回收未引用的部分。 |
| QEMU 启动时 | `-kernel bin/ucore.img` 把内核镜像连同嵌入字节放入 guest 物理内存，OpenSBI 把控制权交给内核。 |
| `exec` 时 | 内核按 program header 把被选中的 ELF 段装进进程私有页，建立用户映射和栈，此后 `_start` 才能在 U 态取指。 |

常见操作系统会从文件系统找到 ELF，建立与文件段对应的映射，常结合按需缺页以及动态链接器。本实验使用嵌入镜像的静态程序和即刻分配的用户页，让实验可以在文件系统等机制之前验证 U 态启动。 [Makefile](../code/Makefile) · [用户链接脚本](../code/tools/user.ld)

### `load_icode` 按什么顺序处理 ELF

1. 校验 ELF 头和程序头表。代码检查文件大小、魔数、ELF64、小端、可执行类型、RISC-V 机器号、程序头大小与数量。先做偏移和长度的减法式边界检查，避免 `offset + size` 溢出。
2. 创建新 mm 和新的 Sv39 根页表。根页表复制内核启动页表，继承内核共用映射，后续在用户地址区间建立进程专有映射。
3. 遍历 `PT_LOAD`。`p_offset` 是段在 ELF 里的文件偏移，`p_va` 是目标虚拟地址，`p_filesz` 是文件字节数，`p_memsz` 是应在地址空间保留的字节数。检查 `p_filesz ≤ p_memsz`、页区间不重叠、段不侵入栈、入口位于可执行段。
4. 将每个段的 VMA 和 PTE 设为对应的 R/W/X/U 权限。Sv39 的 W=1、R=0 是保留组合，因此代码给可写页同时赋予 R。先清零物理页，再用页与文件有效虚拟区间的交集复制字节。剩余部分保持零值，覆盖 BSS、段首偏移和最后不足整页的尾部。
5. 为用户栈创建大小为 1 MiB 的 VMA，最低页保持未映射，其余页分配并置零。若有分配失败，清除已建立映射、页表、VMA 和 mm。
6. 装载完整后才提交 `current->mm` 和 `pgdir`。写入 `satp` 并刷新 TLB，`fence.i` 同步即将执行的新指令。清理 trapframe 并设置 `sp=USTACKTOP`、`epc=e_entry`、`SPP=0`、`SPIE=1`。 [ELF 装载实现](../code/kern/process/proc.c#L392)

假设有一个段 `p_va=0x800123`、`p_filesz=0x1000`、`p_memsz=0x1800`。VMA 页区间为 `[0x800000, 0x802000)`。文件字节落入 `[0x800123, 0x801123)`。两页分别复制 `0xedd` 和 `0x123` 字节。`[0x801123, 0x801923)` 属于段内需清零区域，而页对齐引入的前后空隙同样已清零。这个算例可以用来解释为什么不能对每个物理页简单执行一次固定 4 KiB 的文件复制。

### `do_execve` 与原进程发生什么关系

参数初检失败时，可以用错误码回到旧程序。用户提供的名称和 ELF 缓冲区可能就在旧地址空间中，所以装载前先保留到内核内存。随后切回内核页表，分离 `old_mm`，引用数归零才销毁。新 ELF 装载成功后更新名称并以新入口继续。旧映像已经释放之后的装载失败，通过 `do_exit(ret)` 让父进程回收并拿到错误码。`fork` 新建 PID，`exec` 使用调用者现有 PID 和亲属关系。 [do_execve](../code/kern/process/proc.c#L556)

## 6. 模块三的普通 fork（答辩重点）

### 6.1 `do_fork` 怎样创建并发布子进程

1. 检查 `nr_process` 是否达到上限。达到上限返回 `-E_NO_FREE_PROC`。
2. `alloc_proc` 创建初始 PCB，状态为 `PROC_UNINIT`，PID 初值为 -1，默认 `pgdir` 指向内核启动根页表。令 `proc->parent = current`，这一步只改子 PCB，父亲的链表还没有更新。
3. `setup_kstack` 分配两个连续物理页，作为子进程独立的内核栈。这让父子即使从相同的用户 PC 继续，内核调用链也能独立保存。
4. `copy_mm` 准备子进程的 mm 和根页表。失败时保留负错误码，清理内核栈及 PCB。`copy_thread` 准备子进程第一次运行的 `context` 和 `trapframe`。
5. 局部关中断后执行 `get_pid → hash_proc → set_links`，得到唯一 PID，加入哈希桶和全局进程链表，接入父进程的子链表，并增加 `nr_process`。这些结构从这一刻开始能找到子进程。
6. `wakeup_proc` 将 PCB 置为 `PROC_RUNNABLE`，函数返回子 PID。调度器何时选择子进程由可运行进程与调度时机决定。

`do_fork` 的两个清理标签体现了资源获取顺序。内核栈申请失败只释放 PCB，地址空间复制失败先由 `copy_mm` 清理自己的地址空间，再释放内核栈与 PCB。分配阶段还未登记 PID 和进程关系，所以无需撤销哈希表或修补父进程的 `cptr`。在当前单核内核路径上，复制、发布和变为可运行之间有明确的顺序，多核实现还需针对进程数、并发可见性和页表更新设计锁。 [do_fork](../code/kern/process/proc.c#L706)

### 6.2 `copy_mm` 的三个分支

| 条件 | 子进程拿到什么 | 计数变化 |
| --- | --- | --- |
| `current->mm == NULL` | 继续使用 `alloc_proc` 初始化的内核页表根，`proc->mm` 保持为空 | 无用户 mm 引用 |
| 已有 mm，且 `clone_flags & CLONE_VM` | 同一个 `mm` 和同一个 `mm->pgdir` | 原 mm 的 `mm_count + 1`，未为每个 PTE 增加引用 |
| 已有 mm，未指定 `CLONE_VM` | `mm_create → setup_pgdir → lock_mm(old_mm) → dup_mmap_cow → unlock_mm → 提交` | 新 mm 的 `mm_count=1`，每建立一个共享映射就增加原物理页的引用 |

`setup_pgdir` 取得新根页表后复制 `boot_pgdir_va`，保留进入内核所需的映射。普通 fork 再为对应用户 VMA 建立新映射。新根的 `proc->pgdir` 是内核虚拟地址，`proc_run` 用 `PADDR` 把它转成物理地址后写 `satp`。`mm_count` 管同一个 mm 的生命周期，`page_ref` 管物理页有多少引用。共享同一 mm 只增加前者。不同 mm 各自有 PTE 映射同一物理页时才涉及后者。

对子 mm 的提交发生在复制全部成功之后。若建根失败，直接销毁 mm。若 `dup_mmap` 失败，`exit_mmap` 先解除已建立的映射，再回收空中间级页表，随后 `put_pgdir` 释放根页，`mm_destroy` 释放各 VMA 和 mm。用源 mm 锁让复制期间地址空间描述保持一致。 [copy_mm](../code/kern/process/proc.c#L347) · [exit_mmap](../code/kern/mm/vmm.c#L253)

### 6.3 `dup_mmap` 与 `copy_range` 为什么分开

`dup_mmap` 在 VMA 层复制区间与 `VM_READ/WRITE/EXEC/STACK`，目标 VMA 有自己的节点和 `vm_mm`。当前实现先建立全部 VMA，再遍历各区间调用 `copy_range`。VMA 允许存在未映射页，因此有 VMA 不等同于已经有有效 PTE。用户栈的最低页就是例子。

`copy_range` 在页表层处理 `[start,end)`，要求区间页对齐并且在用户范围内。对每个虚拟页执行以下步骤。

1. `get_pte(from, addr, 0)` 查询源，`NULL` 或 `PTE_V=0` 时直接跳过。这里不在源中补页表或补页面。
2. `get_pte(to, addr, 1)` 按需建立目标 Sv39 中间页表，要求目标叶子为空。即使后续数据页分配失败，已出现的空中间页表也由清理路径回收。
3. 取源 PTE 低 10 位权限和软件标志，用 `pte2page` 定位源物理页的 `Page`。`alloc_page()` 新建数据页，经 `page2kva` 的内核直接映射把整页 4096 字节复制过去。
4. 通过 `page_insert` 将新页映射到子进程相同的用户虚拟地址，并更新物理页引用及 TLB。若源页带 `PTE_COW`，目标页已经私有，清 COW 并恢复 W。src 映射对此分支保持原有权限。

例如父进程 `0x800000` 映射到物理页 A，父页内容首字节为 `0x5a`。普通 fork 后子进程的 `0x800000` 映射到另一物理页 B，也读到 `0x5a`。子进程对 B 的写入不影响 A。若下一个虚拟页只有 VMA、没有有效 PTE，对应子地址同样保持未映射。 [VMA 复制](../code/kern/mm/vmm.c#L206) · [页复制](../code/kern/mm/pmm.c#L438) · [页表构造](../code/kern/mm/pmm.c#L280)

### 6.4 父子如何得到不同的 fork 返回值

```text
父：ecall → epc+=4 → do_fork(0,0,当前 trapframe) → 返回 PID
    → syscall 把 PID 赋给父 trapframe.a0 → sret

子：copy_thread 复制父现场（已含 epc+4），改子 trapframe.a0 为 0
    → 调度选中子项 → proc_run 写 satp → switch_to
    → forkret → forkrets → __trapret → sret
```

`copy_thread` 的栈选择分三种。显式传入非零 `stack` 就使用该值。`stack=0` 且现场来自 S 态时，使用子内核栈上的 trapframe 地址，供内核线程入口开始工作。`stack=0` 且来自 U 态时，继承父现场的用户 `sp`。普通 fork 给子进程新映射了相同范围的栈页，所以继承虚拟地址可以继续使用原来的 C 栈帧和局部变量。父执行系统调用的 C 栈没有复制到子进程，两条路径通过各自的现场在用户态汇合。 [copy_thread](../code/kern/process/proc.c#L687) · [系统调用分发](../code/kern/syscall/syscall.c)

### 6.5 退出路径为什么也关系到 fork 正确性

`page_insert` 会给所插入的页加引用。若相同 VA 已映射同一物理页，净引用不变，权限可以更新。若原来映射另一页，则移除旧映射并减少旧页的引用。`unmap_range` 清除叶子映射，物理页引用归零才释放。`exit_range` 负责判断中间页表是否空，再回收页表页，一个中间页表可能覆盖多个 VMA。`exit_mmap` 先逐 VMA 解映射，随后逐 VMA 清理页表。共享页和普通复制页因而可以共用退出路径。 [页表更新与回收](../code/kern/mm/pmm.c) · [exit_mmap](../code/kern/mm/vmm.c#L253)

### 6.6 复杂度与空间开销

设 VMA 数量为 `V`，各区间覆盖的虚拟页总数为 `N`，有效映射有 `P`。当前 `copy_range` 扫描 `N` 个页位点，普通复制的数据搬运有 `P × 4096` 字节，还需要私有页表和 VMA。`insert_vma_struct` 每次从链表头寻找顺序插入点，复制大量 VMA 时这一部分最坏为 `O(V²)`。以当前用户栈为例，即使只用了几个栈页，普通 fork 仍复制 255 个已映射页，约 1020 KiB 的栈页数据。这正是立即 `fork` 后马上 `exec` 场景使用 COW 的动机。COW fork 仍有 VMA、页表、PTE 遍历和计数开销，省下的是当场分配和复制用户数据页的开销。 [VMA 实现](../code/kern/mm/vmm.c) · [copy_range](../code/kern/mm/pmm.c#L438)

## 7. COW fork 侧共享建立（答辩重点）

当前默认 `sys_fork → do_fork → copy_mm → dup_mmap_cow`。`dup_mmap` 保留作为深拷贝实现供内核测试比较。COW 覆盖共享建立、用户写缺页、内核写回、失败回滚和退出释放。 [成员 C 范围与接口](../MEMBER_C.md) · [COW 实现](../code/kern/mm/vmm.c)

### 7.1 页的状态转换

| 源页状态 | COW fork 后的父方 | 子方 | 物理页引用变化 |
| --- | --- | --- | --- |
| `W=1, COW=0` | `W=0, COW=1` | `W=0, COW=1`，同一 PPN | `+1` |
| `W=0, COW=1` | 保持 COW | 同一 PPN，保持 COW | `+1` |
| `W=0, COW=0`，例如代码页 | 保持原只读或执行权限 | 同一 PPN，保持原权限 | `+1` |
| 无有效映射 | 无有效映射 | 无有效映射 | 无变化 |
| 目标分配失败 | 父 PTE 全部保留原值 | 部分 VMA 或页表由调用方回收 | 无变化 |

硬件通过 W 位判断写权限，`PTE_COW` 是内核软件标志。只把原可写页标成 COW，写缺页处理才能区分合法的延迟复制和本来无权写入的页。以三代共享举例，物理页 A 初始引用为 1，`P → C` 后为 2，`C → G` 后为 3。G、C 先后退出并解除映射，引用降为 2、1。此时 P 的 PTE 仍可带 COW，因为解除另一方的映射并未修改 P 的 PTE。最终 P 退出，引用变成 0，物理页才能归还分配器。

### 7.2 先分配，后提交

1. `dup_mmap_cow` 的调用约定是持源 mm 锁，目标是已有根、没有 VMA 的新 mm。复制所有 VMA，并为源的每个有效映射预分配目标页表路径。
2. 当全部可能失败的分配成功后，第二遍调用 `copy_range(..., true)`。区间级的预检也能保证直接调用时，该区间分配失败不改变父 PTE。跨多个 VMA 依靠 `dup_mmap_cow` 的全局预分配保证原子性。
3. 提交时用 `page_insert` 在子表映射同一 `Page`，加物理页引用，再写父 PTE 并调用 `tlb_invalidate`。否则父进程可能仍缓存带 W 的旧翻译，直接写入共享物理页。

反例可以用两个 VMA 说明。若完成第一个 VMA 就撤销父写权限，随后第二个 VMA 的子页表分配失败，单纯销毁子 mm 无法恢复第一个 VMA 对应的父 PTE。当前代码在全局预分配完成前不进入权限修改阶段，测试会在多个空闲页预算下比对父 PTE 原值和源页引用。 `sfence.vma` 针对本 hart，上下文切换写 `satp` 后也刷新 TLB。多核地址空间同步需要远端 TLB 失效机制。 [dup_mmap_mode](../code/kern/mm/vmm.c#L206) · [COW 映射提交](../code/kern/mm/pmm.c#L438)

### 7.3 写缺页后怎样恢复执行

用户 store page fault 的异常号为 15。`exception_handler` 把 `tf->tval` 传给 `cow_store_fault`，后者加锁并检查可写 VMA 与只读 COW PTE。若物理页引用数大于 1，分配并复制新页，再通过 `page_insert` 安装私有可写映射、减少旧页引用并刷新 TLB。只剩一个引用时在原物理页上恢复 W 并清除 COW。成功后 `epc` 保留故障指令地址，`sret` 重新执行原存储指令。真正只读页写入以 `-E_FAULT` 退出，分配失败以 `-E_NO_MEM` 退出。`do_wait` 经 `copy_to_user` 写退出码，该函数在写任何字节前检查整个缓冲区的页权限，并按需解决 COW。 [缺页分发](../code/kern/trap/trap.c) · [写缺页恢复与内核写回](../code/kern/mm/vmm.c)

手册提到 Dirty COW。对应的防御性知识点是让权限判断、映射状态、引用计数和实际写入目标始终一致，避免状态变化后沿用过时判断。当前实验覆盖匿名用户页的共享与写入，完整系统的文件映射、页缓存和竞争场景涉及额外机制。 [模块三设计实验记录](module3.md)

## 8. 模块四、调度与进程生命周期

| 起点 | 操作 | 结果 |
| --- | --- | --- |
| `PROC_UNINIT` | `wakeup_proc` | `PROC_RUNNABLE`，可参与调度 |
| `PROC_RUNNABLE` | `do_wait` 有子进程但都没退出 | `PROC_SLEEPING`，等待条件为 `WT_CHILD` |
| `PROC_SLEEPING` | 子退出或收到需要唤醒的 kill | `PROC_RUNNABLE`，醒后重新检查条件 |
| 正在运行 | `do_exit` | `PROC_ZOMBIE`，留退出码与待回收资源 |
| `PROC_ZOMBIE` | 父进程 `do_wait` | 从哈希表、全局表、亲属链移除，释放内核栈和 PCB |

### `do_exit` 分两阶段释放的原因

当前进程先切回内核页表并刷新 TLB，再减少 mm 引用。引用归零才清映射、页表和 VMA。接着设置 `PF_EXITING`、`exit_code` 和 `PROC_ZOMBIE`，唤醒等待的父进程。孩子改接到 `initproc`，其中已经是僵尸的孩子也可以唤醒 init。最后 `schedule` 交出 CPU。进程的 `do_exit` 仍在自己的内核栈上执行，PCB 又承载父进程所需的退出码和进程关系，因此栈和 PCB 由父进程或 init 的 `do_wait` 释放。`idleproc` 和 `initproc` 有特殊职责，`do_exit` 禁止两者退出。 [do_exit](../code/kern/process/proc.c#L762)

### `do_wait` 怎样避免丢失唤醒

PID 负值返回错误，PID 0 选择任一子进程，正值查哈希表再确认 `child->parent == current`。返回码指针可以为空。进入循环后，若找到已退出的孩子就写回退出码并回收，若根本没有满足条件的孩子则返回 `-E_BAD_PROC`。只有确实存在仍未退出的孩子才等待。检查子状态、置 `PROC_SLEEPING` 与 `WT_CHILD`、调用 `schedule` 都在同一个关中断区间内，避免子进程在检查和阻塞之间退出而找不到等待者。恢复运行后重新检查条件，唤醒原因可能是任一孩子退出或 kill。 [do_wait](../code/kern/process/proc.c#L626)

### `yield`、`kill`、时钟中断分别怎么触发调度

- `do_yield` 只设置 `need_resched`。`trap()` 在准备返回 U 态时看到标志才调用 `schedule`。若没有其他可运行进程，同一进程可以继续执行。
- `do_kill` 给目标设置 `PF_EXITING`，如果目标正在睡眠可以唤醒它。目标在用户 trap 返回路径或被唤醒的等待路径中看到退出标志，再由自己走 `do_exit(-E_KILLED)`。
- S 态时钟中断重新设置下次时钟，再令 `current->need_resched = 1`。用户态纯计算循环即使不 `yield` 也能因时钟 trap 让出 CPU。当前代码在从 U 态进入的 trap 返回前调度，内核态 trap 通常返回原内核现场。
- `schedule` 清当前标志，从当前进程的链表位置往后找 `PROC_RUNNABLE`，找不到就选 idle。`proc_run` 更新 `current`、写 `satp`、刷新 TLB，`switch_to` 切到目标 PCB 保存的内核上下文。`PROC_RUNNABLE` 同时包含正在运行和排队可运行两种情形。 [trap](../code/kern/trap/trap.c) · [进程控制](../code/kern/process/proc.c) · [调度器](../code/kern/schedule/sched.c)

## 9. WSL 测试证据和故障排查

### 9.1 模块三实际测了什么

已保存的 WSL Ubuntu 22.04 测试使用 GCC 10.2、QEMU 6.2 和 OpenSBI 0.9。模块三 8 组、模块二回归 5 组。模块三脚本在临时副本中构建。`internals` 将测试代码注入临时副本的 `proc.c`，可以直接调用静态内核函数。正式启动路径由其余用户程序用例验证。 [模块三脚本](../code/tools/check_module3.py) · [模块二脚本](../code/tools/check_module2.py)

| 场景 | 观察或断言 | 源码与结果 |
| --- | --- | --- |
| 普通复制与 COW 分配失败 | 分别限制为 0–7 个空闲物理页。销毁临时目标后物理页数恢复，失败时父 PTE 原值不变，源页引用恢复。 | [内核测试](../code/tools/test_module3.c) · [内核日志](../validation/module3-final/internals-qemu.log) |
| COW 状态 | 父子和第三个 mm 指向同一原页，物理页引用为 3，原可写页两边都只读且带 COW，真正只读页维持原权限，未映射页保持空洞。释放目标后原页引用回到 1。 | [内核日志](../validation/module3-final/internals-qemu.log) |
| `do_fork` 失败与上下文 | 达到进程上限返回 `-E_NO_FREE_PROC`。0–12 页预算覆盖分配失败。检查 `a0/sp/epc`、子 PCB 的发布状态、进程数、亲属链及回收。 | [内核测试](../code/tools/test_module3.c) |
| `module3` | 父亲全局数组跨页和局部变量有已知值。子进程修改它们，孙进程读取修改后再写，逐层 `waitpid` 检查退出码和相互隔离。 | [用户测试](../code/user/module3.c) · [运行日志](../validation/module3-final/module3-qemu.log) |
| `forktest` | 创建并等待 32 个孩子，检查无额外可等待进程，启动时和全部结束后的页数相等。 | [运行日志](../validation/module3-final/forktest-qemu.log) |
| `forktree` | 二叉树递归派生 4 层，运行到最深的 `0000` 与 `1111` 分支，检查子孙退出后的回收。 | [运行日志](../validation/module3-final/forktree-qemu.log) |
| `exit` / `badarg` | 指定 PID 取得退出码、重复等待失败、非法 PID 和用户指针被拒绝。 | [exit 日志](../validation/module3-final/exit-qemu.log) · [badarg 日志](../validation/module3-final/badarg-qemu.log) |
| `spin` / `waitkill` | 时钟调度让父进程能终止忙循环子进程，睡眠的等待者能被 kill 唤醒，孤儿由 init 收养。`waitkill` 脚本判定依赖全局收尾和无 panic，具体过程可看日志。 | [spin 日志](../validation/module3-final/spin-qemu.log) · [waitkill 日志](../validation/module3-final/waitkill-qemu.log) |
| 模块二回归 | `internals`、`hello`、`yield`、`pgdir`、`module2`，涉及 ELF 检查、BSS、栈、实际 exec 替换、等待与回收。 | [ELF 内核回归](../validation/module2-regression-final/internals-qemu.log) · [用户 exec 回归](../validation/module2-regression-final/module2-qemu.log) |

`init check memory pass.` 说明测试中所有用户进程退出并回收以后，`nr_process` 恢复到 2，物理空闲页数恢复至 `init_main` 的基线，且 init 的子链为空。COW 新增用例还断言了多引用复制、单引用复用、内存不足时保留源 PTE、申请跨两页的缓冲区时拒绝部分写入，以及只读页拒绝。当前 `make grade` 使用 `-kernel` 并直接读取串口，QEMU 4.1.1 下已通过。 [当前 COW 内核日志](../validation/module3-qemu411/internals-qemu.log) · [当前 COW 用户日志](../validation/module3-qemu411/module3-qemu.log) · [评分脚本](../code/tools/grade.sh)

当前评分为 **130/130**。`faultread`、`faultreadkernel`、`testbss` 均另行在 WSL 复跑，三个用例都打印了 `all user-mode processes have quit.` 和 `init check memory pass.`。 [QEMU 4.1.1 评分日志](../validation/cow-grade/qemu-4.1.1-current-grade.log) · [非法读日志](../validation/cow-grade/faultread-qemu.log) · [非法内核地址读日志](../validation/cow-grade/faultreadkernel-qemu.log) · [越界写日志](../validation/cow-grade/testbss-qemu.log)

### 9.2 能讲清楚的四次排错

| 现象 | 如何定位 | 修复与验证 |
| --- | --- | --- |
| fork 子进程从正确 PC 返回，却无法正常使用局部变量 | `sys_fork` 传入 `stack=0`。旧逻辑把这个情况统一改成内核栈指针。跟踪 `copy_thread` 和 `RESTORE_ALL` 的 x2 槽即可发现。 | 用 SPP 区分用户现场与内核线程，用户路径继承旧 `sp`。内核测试查现场字段，实际用户测试查 C 局部变量。 |
| 大量 fork 后 init 的页数断言失败 | 小用例通过，大用例需要额外 PCB/VMA 堆页。旧 SLOB 释放对象只合并空闲块，完整空闲页也停留在 SLOB。 | 归还合并块中完整的物理页，保留两边的不足一页片段。实验过程中还发现刚扩容的整页不能立即归还，否则分配器会重复取回同一页。用 32 子进程与多层进程树回归。 |
| 内存紧张测试卡死或空闲块链表异常 | 检查物理页分配器的有序链表。在末尾插入 `base` 后继续遍历，会再次看到刚插入的节点。 | 两处插入路径在成功后 `break`，以低内存测试和 PMM 自检验证。 |
| `spin` 已打印子进程在忙循环，父进程无后续输出 | 对照时钟输出和调度入口。timer 仍在计数，但旧逻辑未设置 `need_resched`。 | 由时钟触发调度请求，使从 U 态进来的 timer trap 在返回前能切换。用 `spin`、`waitkill` 验证。 |

如果现场只有 30 秒讲一个 bug，选用户栈问题。先指出 `sys_fork` 的第二个实参是 0，再指出 `context.sp` 和 `tf->gpr.sp` 的用途，最后指出 `LOAD x2` 与用户测试中的局部变量断言。这四处代码连在一起就能说明原因与修复。 [PMM](../code/kern/mm/default_pmm.c) · [SLOB](../code/kern/mm/kmalloc.c) · [成员 C 说明](../MEMBER_C.md)

## 10. 现场演示手册

### 10.1 先复现模块三

进入 WSL Ubuntu 22.04 后执行。

```bash
export PATH=/usr/bin:/bin
cd /mnt/c/Users/zyc/Desktop/操作系统/OS/lab5/code

# 单独演示用户态父子隔离，结果单独记录到临时目录
lab5_demo_logs=$(mktemp -d /tmp/lab5-demo-XXXXXX)
python3 tools/check_module3.py --case module3 --logs "$lab5_demo_logs"
tail -n 12 "$lab5_demo_logs/module3-qemu.log"

# 老师要求证明失败回滚和 COW 引用计数时运行
python3 tools/check_module3.py --case internals --logs "$lab5_demo_logs"
tail -n 15 "$lab5_demo_logs/internals-qemu.log"
```

看到 `module3 isolation and nested fork PASS` 时可以讲真实的父子孙三个用户进程。看到 `[Module C] COW sharing permissions repeated fork and teardown PASS` 时讲内核对共享建立的检查。两种用例最终都应出现 `all user-mode processes have quit.` 和 `init check memory pass.`。普通 QEMU 前台演示下，`Ctrl+A` 然后按 `X` 退出 QEMU。若日志只停在 OpenSBI，先执行 `command -v riscv64-unknown-elf-gcc qemu-system-riscv64`，用 `/usr/bin` 的实验工具组合核对启动参数。 [最终结果与环境](../MEMBER_C.md)

### 10.2 用 guest GDB 看 `ecall` 和 `sret`

在 WSL 两个终端处于相同的 `lab5/code` 下。先构建含 fork 的 `exit` 用例，再使用 QEMU 自带的 guest GDB stub。符号文件与实际镜像必须来自同一次构建。

```bash
# WSL 终端一
export PATH=/usr/bin:/bin
make -j2 build-exit
riscv64-unknown-elf-objdump -d obj/__user_exit.out | awk '/ecall/ {print}'
qemu-system-riscv64 -machine virt -nographic -bios default \
  -kernel bin/ucore.img -s -S
```

```bash
# WSL 终端二，使用系统的多架构 GDB
/usr/bin/gdb-multiarch bin/kernel
```

```gdb
set architecture riscv:rv64
target remote localhost:1234
add-symbol-file obj/__user_exit.out
hbreak do_fork if current->mm != 0
continue
print/x tf->epc
print/x tf->gpr.a0
print/x tf->gpr.sp
x/i tf->epc-4
disassemble __trapret, forkrets
```

`hbreak do_fork` 的条件过滤启动时创建内核线程的调用。在 WSL 的 `build-exit` 实测中，断点拿到 `clone_flags=0`、`stack=0`、`tf->gpr.a0=2`、`tf->gpr.sp=0x7fffff40`。`tf->epc=0x800108`，回看 `tf->epc-4` 是 `0x800104 <syscall+44>: ecall`。这些地址以当前构建为准。检查父方返回时的 `a0`，可以从 `disassemble __trapret, forkrets` 找出当前内核的 `sret` 指令地址，对其设硬件断点，用 `a0` 和 `sepc` 的条件过滤到同一条 fork 的父返回或子返回。

要观测执行 `ecall` 的瞬间，可以在已经加载用户 ELF 符号后，对反汇编中对应的用户 `ecall` 地址设置硬件断点。多个系统调用可能复用同一 `ecall` 指令地址，用 `a0 == 2` 过滤 fork。观察以下量时先记录 `pc/a0/a1/sp`，再单步执行。

| 位置 | 观察 |
| --- | --- |
| 用户 `ecall` 前 | `pc` 在用户 ELF，`a0=2`，`sp` 在用户栈 |
| 到 `__alltraps` 后 | `scause` 是用户 ecall，`sepc` 仍指向旧指令，汇编随后交换 `sp/sscratch` |
| `do_fork` 内 | `tf->epc` 已推进，`tf->gpr.sp` 保留用户值，当前 CPU 的 `sp` 已在内核区 |
| 对应的父 `sret` 前 | `sepc` 仍是用户下一条指令，`a0` 是子 PID，最后一次 load 后 `sp` 回到用户地址 |
| 对应的子 `sret` 前 | `sepc` 和用户 `sp` 继承父现场，`a0=0`，`satp` 对应子页表 |

下面是 WSL 中同一轮 `build-exit` 的两次 `sret` 断点结果。硬件断点设在当前构建反汇编得到的 `sret` 地址，条件为 `$sepc == 0x800108`。

| 调试断点 | `sepc` | `a0` | `sp` | `satp` |
| --- | --- | --- | --- | --- |
| 父进程恢复后、`sret` 前 | `0x800108` | `3`（子 PID） | `0x7fffff40` | `0x80000000000804c9` |
| 子进程恢复后、`sret` 前 | `0x800108` | `0` | `0x7fffff40` | `0x80000000000805d1` |

两者的用户返回地址和用户栈虚拟地址相同，`satp` 的根页号分别为 `0x804c9` 和 `0x805d1`。现场展示时可以用新构建得到的地址和 PID 替换表里的数值。

GDB 的 `si` 使用 CPU 单步语义。若不能直接停到 trap 标签，预设 `hbreak __alltraps` 后继续。CSR 是否能用 `info registers sepc scause sstatus sscratch satp` 查看由 GDB stub 暴露的寄存器决定，也可以用 `trapframe` 中保存的对应字段。手册里内核 GDB 起初找不到 `user/libs/syscall.c`，是因为 `bin/kernel` 只有内核链接产生的符号，嵌入的用户 ELF 字节不会自动注册其调试符号。 [构建规则](../code/Makefile) · [用户链接脚本](../code/tools/user.ld) · [trap 返回汇编](../code/kern/trap/trapentry.S)

### 10.3 手册的双 GDB 分支与 QEMU TCG

guest GDB 查看 guest RISC-V 寄存器、指令和内核数据结构。host GDB 调试 QEMU 进程本身，需要有调试符号的 QEMU 和配套源码。第一次暂停在 guest `ecall` 前时，在 host GDB 中给对应的执行 helper 或异常分发设置断点，再继续 host，然后让 guest 执行那条指令。`sret` 同理。旧的断点及时停用，避免后续每次用户系统调用都中断调试。函数名字以当前 QEMU 源码和符号为准，可在源码目录用 `rg -n 'trans_(ecall|sret)|helper_sret|cpu_do_interrupt' target/riscv` 定位。

TCG 把 guest 指令块翻译成中间操作，再生成 host 代码。执行时可以直接运行已经缓存的翻译块。要观察 CSR 动作，可以记录 TCG 的翻译块输入，再在运行时异常分发和返回 helper 处设置宿主断点。与 Lab2 的共同点是用 guest GDB 定位目标指令，再用宿主 GDB 观察模拟器动作。这次观察的是特权级和 trap 状态，Lab2 观察地址翻译与页表查找。

已在 WSL 用 QEMU 4.1.1 实跑双 GDB。宿主记录 `ecall` 的 `priv=0`、`cause=8`、`delegated=1`，guest 在 `do_fork` 看到 `tf->epc=0x800108`。两次 `sret` 的目标 PC 相同，父进程 PID 2 的 `a0=3`，子进程 PID 3 的 `a0=0`。汇总报告提供脚本命令、QEMU 源码函数和原始日志。 [实验报告](report.md#qemu-411-双-gdb-实测) · [宿主日志](../validation/dual-gdb/host-gdb.log) · [来宾日志](../validation/dual-gdb/guest-gdb.log)

## 11. 高频追问与口述练习

| 老师可能问 | 先说的答案 |
| --- | --- |
| Lab5 相比 Lab4 多了什么？ | Lab4 保存内核线程上下文，Lab5 同时管理用户态现场、用户页表和从 U 态获取内核服务的入口。 |
| 为什么 `ecall` 推进 `epc`，普通缺页成功后通常不推进？ | `ecall` 已被处理完，应该继续下一条。合法缺页修好后要重试造成异常的原访存指令。 |
| `sscratch` 存什么？刚陷入又存什么？ | U 态执行期间暂存内核栈顶。进入汇编后临时接住旧 sp，保存到 x2 槽后清零。 |
| 为什么 `sret` 能第一次进入 U 态？ | 软件预先准备了满足恢复约定的 trapframe，`__trapret` 安装 `sepc` 和 `SPP=0`，`sret` 按 CSR 状态返回。 |
| 用户 `main` 的返回值去哪里？ | `_start` 调 `umain`，`umain` 将 `main` 的返回值传给 `exit`，随后父进程可通过 `waitpid` 取得。 |
| 只复制 VMA 会怎样？ | 子进程知道虚拟区间和逻辑权限却没有实际 PTE，用户取指或访存不能正常继续。 |
| 为什么 fork 后父子同一个 VA 可以装不同内容？ | 切换进程会切换 `satp`。两个进程相同虚拟页号走各自页表，普通 fork 指向不同 PPN。 |
| 两个进程是否会同时从同一个内核 C 函数返回？ | 父亲从自己的 `syscall` 调用链恢复。孩子由 `switch_to` 运行 `forkret`，依据合成的现场回到用户代码。 |
| 父亲一定先打印吗？ | 返回值语义与调度顺序无关。调度时机由可运行进程、timer 等决定。 |
| `fork` 之后立刻 `exec` 为什么适合 COW？ | 新映像会替换子进程的旧用户页，大量深拷贝数据可能从未被使用。共享把复制推迟到实际需要写的页。 |
| `CLONE_VM` 和 COW 的不同点？ | `CLONE_VM` 共用一个 mm 和同一组 PTE，写入通常立即共享。COW 各有 mm 和 PTE，通过撤销硬件写权限，在后续写路径分离。 |
| 写保护页是不是都能走 COW？ | 查原 VMA 写权限和有效 COW 标志。真正只读页没有 COW 标志，不能通过写缺页升级权限。 |
| 只剩一个共享者的 COW 页为何还可能只读？ | 其他映射退出只减少页引用。最后一个进程第一次合法写入时可通过缺页路径恢复 W，省去复制。 |
| 页表修改后为什么刷 TLB？ | CPU 可能还缓存旧 PPN 或旧 W 位。COW 下缓存旧 W 会破坏写保护。 |
| 页回收要释放哪个引用？ | 进程退出时先减 `mm_count`。最后一个使用者销毁 mm 时，每个解除的 PTE 再减少对应 `page_ref`。 |
| 什么是僵尸？什么是孤儿？ | 僵尸描述已经退出但 PCB 尚待回收的状态。孤儿描述父进程已经退出、需要重新指定父进程的关系。 |
| `kill` 已返回 0，目标肯定退出了吗？ | 返回 0 表示请求成功设置。目标在自身的 trap 返回或等待检查中实际退出。父进程通过 `wait` 取得退出结果。 |
| 为什么调度器关中断？ | 防止当前进程、状态和调度链更新时受到同 hart 的异步中断干扰。多 hart 的跨核同步需要额外互斥。 |
| `FENCE.I` 和 `SFENCE.VMA` 有什么区别？ | 前者同步将要执行的指令与先前的数据写入，后者关联地址翻译与页表更新。装载 ELF 后可同时需要两者。 |
| `forktest` PASS 能覆盖所有 COW 路径吗？ | 它验证默认 COW 下的多子进程创建和回收。专门的内核和用户态用例另外覆盖写缺页、独占复用、内核写回、权限拒绝和分配失败。 |

### 用板书练习三道题

1. **一次 fork 怎样返回两次。** 左边画父 `tf{epc,a0,sp}`，右边画子 tf 和子 `context`，中间写 `copy_thread`。补上 `syscall` 写父 a0 为 PID 和 `copy_thread` 写子 a0 为 0 的两个时间点。
2. **为什么普通复制、COW 共享、共享整个 mm 的引用数不同。** 分别画两个页表根与两个或一个物理数据页，再画共用根。标出 `mm_count` 数使用者、`page_ref` 数物理页引用。
3. **两段 VMA 的 COW 中途 OOM 怎么回滚。** 写第一段已经预分配，第二段页表分配失败。说明此时父 PTE 和 Page 引用未改变，目标 VMA、空页表、根页、PCB 和内核栈由相应层清理。

## 12. 和操作系统原理的对应

| 概念 | 在 Lab5 的落点 | 向完整系统扩展时的问题 |
| --- | --- | --- |
| 权限隔离与受控入口 | U/S 特权级、`PTE_U`、`ecall` 与 `sret` | 权限模型、信号、系统调用 ABI 维护 |
| 虚拟内存与进程映像 | `mm_struct`、VMA、Sv39、ELF `PT_LOAD` | 文件映射、页缓存、按需装载、换页 |
| 进程创建与映像替换 | `fork` 新建执行实体，`exec` 替换映像 | 文件描述符继承、线程组、动态链接、运行时装载 |
| COW 与共享页寿命 | 独立页表、软件 COW 位、物理页引用 | 完整缺页路径、内核向用户内存写入、多核页表同步 |
| 阻塞、调度与回收 | `WT_CHILD`、timer、`schedule`、僵尸、init 领养 | 多核调度、抢占策略、信号交互、原子唤醒协议 |

答辩前能脱离文档回答三件事即可检查准备程度。第一，按代码走一遍从 OpenSBI 到第一个用户 `main`。第二，手画一次用户 fork 的父子 trapframe 和页表变化。第三，挑一个测试日志解释它验证了哪条不变量，以及完整 COW 还需要经过哪条写路径。 [模块三实验报告](module3.md)
