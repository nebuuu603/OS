## 模块一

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

## 模块二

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

## 模块三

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

## 模块四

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

## challenge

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