## 模块一

[PROMPT]
用一次用户态 `waitpid(pid, &code)` 把系统调用链串起来。从 `a0`–`a2` 装参开始，沿 `trapentry.S`、`exception_handler` 和 `syscall.c` 走到 `sret`。请按进入、分发、返回三个时刻列出 `sp`、`sscratch`、`SPP/SPIE`、`epc` 和 `a0` 的值或含义。再对照 S 态陷入，说明切栈哪里不同，并检查非法调用号和退出码指针的返回值。

[RELY]
- 宏定义与常量：`CAUSE_USER_ECALL`、`SYS_exit`、`SYS_fork`、`SYS_wait`、`SYS_exec`、`SYS_yield`、`SYS_kill`、`SYS_getpid`、`SYS_putc`、`SYS_pgdir`。
- 数据结构与全局变量：`current`（当前进程指针）、`current->tf`、`struct trapframe`、`struct pushregs`、`sstatus`、`sepc`、`scause`、`struct mm_struct`、`struct proc_struct`。
- 已有函数与模块：`do_exit`、`do_fork`、`do_wait`、`do_execve`、`do_yield`、`do_kill`、`cons_putc`、`user_mem_check`、`print_pgdir`、`user/libs/syscall.c` 中的用户态封装约定。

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
2. `syscall(void)`：读取 `struct trapframe *tf = current->tf`，取 `num = tf->gpr.a0`，将 `tf->gpr.a1`~`tf->gpr.a5` 填入 `uint64_t arg[5]`。先检查 `num < NUM_SYSCALLS` 和表项非空，再调用对应处理函数并把结果写回 `a0`。无效调用号返回 `-E_INVAL`。
3. `sys_exit(uint64_t arg[])`：从 `arg[0]` 获取退出码 `(int)arg[0]`，调用 `do_exit(error_code)`。
4. `sys_fork(uint64_t arg[])`：调用 `do_fork(0, 0, current->tf)`。`copy_thread` 按用户态来源继承用户栈指针，父进程取得子 PID。
5. `sys_wait(uint64_t arg[])`：取 `pid = (int)arg[0]`、`store = (int *)arg[1]`，若 `store != NULL` 需确保在 `do_wait` 内或调用前结合 `user_mem_check` 检查写权限与地址合法性，返回 `do_wait(pid, store)`。
6. `sys_exec(uint64_t arg[])`：取 `name = (const char *)arg[0]`、`len = (size_t)arg[1]`、`binary = (unsigned char *)arg[2]`、`size = (size_t)arg[3]`，检查 `name` 与 `binary` 所在用户内存合法性后调用 `do_execve(name, len, binary, size)` 并返回结果（注意成功替换映像后需保证新 `trapframe` 不被旧返回值覆盖）。
7. `sys_yield(uint64_t arg[])`：调用 `do_yield()` 并返回其结果。
8. `sys_kill(uint64_t arg[])`：取 `pid = (int)arg[0]`，调用 `do_kill(pid)` 并返回其结果。
9. `sys_getpid(uint64_t arg[])`：直接返回 `current->pid`。
10. `sys_putc(uint64_t arg[])`：取 `c = (int)arg[0]`，调用 `cons_putc(c)` 输出字符并返回 0。
11. `sys_pgdir(uint64_t arg[])`：调用 `print_pgdir()` 打印当前页目录表信息并返回 0。

## 模块二

[PROMPT]
拿一个文件内容小于内存大小的 `PT_LOAD` 段走一遍 `load_icode`。先画出文件字节、BSS 和栈保护页分别落在哪里，再说明每段权限以及新 `trapframe` 如何带程序进入 U 态。用一个格式错误的 ELF 和一次物理页分配失败核对清理路径。最后检查 init 回收用户进程后，进程数和空闲页数是否恢复。

[RELY]
- 宏定义与常量：`KERNEL_EXECVE`、`KERNEL_EXECVE2`、`KSTACKSIZE`、`USTACKTOP`、`USTACKSIZE`、`SSTATUS_SPP`、`SSTATUS_SPIE`、`PTE_U`、`PTE_R`、`PTE_W`、`PTE_X`、`PTE_V`、`VM_READ`、`VM_WRITE`、`VM_EXEC`、`ELF_MAGIC`、`ELF_PT_LOAD`、`WT_CHILD`、`PROC_ZOMBIE`、`PROC_SLEEPING`。
- 数据结构：`struct proc_struct`、`struct mm_struct`、`struct vma_struct`、`struct trapframe`、`struct elfhdr`、`struct proghdr`。
- 已有函数：`proc_init`、`mm_create`、`mm_destroy`、`setup_pgdir`、`put_pgdir`、`exit_mmap`、`mm_map`、`dup_mmap`、`page_insert`、`pgdir_alloc_page`、`lsatp`、`forkrets`、`user_mem_check`、`set_proc_name`、`wakeup_proc`、`schedule`、`do_exit`、`local_intr_save`/`local_intr_restore`。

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
5. `kernel_execve(name, binary, size)`：调用 `do_execve` 准备新 `trapframe`，成功后通过 `forkrets(current->tf)` 进入 `__trapret`，由 `sret` 切换到 U 态。
6. `do_execve(name, len, binary, size)`：检查名称和 ELF 所在区间，将名称和来自旧用户空间的 ELF 保存在内核缓冲区。用 `lsatp(boot_pgdir_pa)` 切换页表并断开旧 mm 的引用，引用为零时释放旧 mm。装载成功后更新进程名。旧映像卸下后若装载失败，调用 `do_exit`。
7. `load_icode(binary, size)`：
   - 确认 `current->mm == NULL`，创建 `mm = mm_create()` 并调用 `setup_pgdir(mm)` 分配页目录。
   - 校验 `elfhdr` 的 `e_magic == ELF_MAGIC`，遍历 `e_phnum` 个 `proghdr`：对 `ELF_PT_LOAD` 段验证 `p_filesz <= p_memsz`，依据权限设置 `vm_flags` 调用 `mm_map` 建立 VMA，逐页调用 `pgdir_alloc_page` 分配物理页并拷贝文件数据（`p_filesz`）与清零剩余内存（`p_memsz - p_filesz`，包含 BSS 段）。
   - 调用 `mm_map` 建立 `[USTACKTOP - USTACKSIZE, USTACKTOP)` 用户栈 VMA，保留最低一页为无映射的保护页，给其余栈页建立用户态可读写映射。
   - 设置 `current->mm = mm` 和 `current->pgdir = (uintptr_t)mm->pgdir`，用 `lsatp(PADDR(mm->pgdir))` 切换页表并刷新 TLB。
   - 清空 `struct trapframe *tf = current->tf`，设置 `tf->gpr.sp = USTACKTOP`、`tf->epc = elf->e_entry`、`tf->status` 清除 `SSTATUS_SPP`（确保返回 U-mode）并置位 `SSTATUS_SPIE`（使能返回后中断）。
8. `do_wait(pid, code_store)`：若 `code_store != NULL` 检查其属于当前进程用户空间且可写；在临界区内查找满足 `pid == 0`（任意子进程）或 `c->pid == pid` 的子进程：若无匹配子进程返回 `-E_BAD_PROC`；若找到 `PROC_ZOMBIE`，需写回时先用 `copy_to_user`，写回成功后用 `unhash_proc`/`remove_links` 移除关系并释放内核栈和 PCB。写回失败则保留该子进程供再次等待；若子进程尚未退出，则置 `current->state = PROC_SLEEPING`、`current->wait_state = WT_CHILD`，调用 `schedule()` 让出 CPU，被唤醒后重新扫描；若 `current->flags & PF_EXITING` 则退出。

## 模块三

[PROMPT]
做一次 `do_fork` 的失败路径走查。假设 PCB 和内核栈都已分配，随后复制地址空间失败，检查哪些对象必须回收、PID 和亲属链是否已可见。再比较 `CLONE_VM`、`dup_mmap` 深拷贝和当前用户 fork 的 COW 映射。请用父子 `a0/sp/epc`、嵌套 fork 以及低内存测试说明结论。

[RELY]
- 数据结构与全局变量：`current`、`proc_list`、`hash_list`、`struct proc_struct`、`struct mm_struct`、`struct vma_struct`、`struct trapframe`、`pte_t`、`pde_t`。
- 宏定义与常量：`CLONE_VM`、`PGSIZE`、`PTE_USER`、`PTE_V`、`E_NO_MEM`、`MAX_PROCESS`。
- 已有函数：`alloc_proc`、`setup_kstack`、`put_kstack`、`copy_thread`、`get_pid`、`set_links`、`hash_proc`、`wakeup_proc`、`mm_create`、`mm_destroy`、`setup_pgdir`、`put_pgdir`、`lock_mm`/`unlock_mm`、`find_vma`、`insert_vma_struct`、`get_pte`、`page_insert`、`page2kva`、`pte2page`、`alloc_page`、`free_page`、`memcpy`、`local_intr_save`/`local_intr_restore`。

[GUARANTEE]
必须实现或修改以下函数：
1. `int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)` (`kern/process/proc.c`)
2. `static int copy_mm(uint32_t clone_flags, struct proc_struct *proc)` (`kern/process/proc.c`)
3. `int dup_mmap(struct mm_struct *to, struct mm_struct *from)` (`kern/mm/vmm.c`)
4. `int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share)` (`kern/mm/pmm.c`)

[SPECIFICATION]
1. `do_fork(clone_flags, stack, tf)`：
   - 检查全局进程数上限（`< MAX_PROCESS`）。
   - 调用 `alloc_proc()` 分配 `proc`，设置 `proc->parent = current`。
   - 调用 `setup_kstack(proc)` 分配内核栈；若失败跳转清理。
   - 调用 `copy_mm(clone_flags, proc)` 复制或共享内存空间；若失败跳转清理内核栈和 PCB。
   - 调用 `copy_thread(proc, stack, tf)` 复制 `trapframe` 并设置子进程返回值 `a0 = 0` 及调度上下文 `context.ra`/`context.sp`。
   - 在关中断临界区（`local_intr_save`/`local_intr_restore`）内：调用 `get_pid()` 分配唯一 PID，调用 `hash_proc(proc)` 加入哈希表，调用 `set_links(proc)` 接入 `proc_list` 和父子兄弟关系链（维护 `parent->cptr` 与 `nr_process++`）。
   - 调用 `wakeup_proc(proc)` 将子进程状态置为 `PROC_RUNNABLE`，返回 `proc->pid`。
2. `copy_mm(clone_flags, proc)`：
   - 获取 `struct mm_struct *oldmm = current->mm`；若 `oldmm == NULL`（内核线程），直接返回 0。
   - 若 `clone_flags & CLONE_VM`，执行 `mm_count_inc(oldmm)`，置 `proc->mm = oldmm`、`proc->pgdir = (uintptr_t)oldmm->pgdir` 后返回 0。
   - 否则创建 `mm = mm_create()` 和 `setup_pgdir(mm)`，在源 mm 锁内用 `dup_mmap_cow(mm, oldmm)` 建立当前用户 fork 的映射。失败时回收新 mm 的映射、页表和 VMA，返回错误码。成功后增加新 mm 的引用并设置 `proc->mm` 和 `proc->pgdir`。
3. `dup_mmap(to, from)`：
   - 断言 `to != NULL && from != NULL`。
   - 顺序遍历 `from->mmap_list`（注意保持区间顺序不重叠），为每个 `vma` 分配 `nvma = vma_create(vma->vm_start, vma->vm_end, vma->vm_flags)`，插入 `to`（`insert_vma_struct(to, nvma)`）。
   - 调用 `copy_range(to->pgdir, from->pgdir, vma->vm_start, vma->vm_end, false)`（非 COW 模式下 `share = false`），若任一步骤失败则返回 `-E_NO_MEM`（由外层 `mm_destroy` 负责回收已建部分）。
4. `copy_range(to, from, start, end, share)`：
   - 断言 `start % PGSIZE == 0 && end % PGSIZE == 0`，且地址处于有效用户区间。
   - 按步长 `PGSIZE` 循环：通过 `get_pte(from, start, 0)` 查源 PTE。跳过无有效映射的页，读取有效页的权限和软件标志，再通过 `pte2page` 定位源物理页。以下两步适用于 `share == false` 的深拷贝路径。
   - 分配新页 `npage = alloc_page()`（若失败返回 `-E_NO_MEM`），通过 `page2kva(page)` 与 `page2kva(npage)` 将源页 `PGSIZE` 字节完整 `memcpy` 到新页。
   - 调用 `page_insert(to, npage, start, perm)` 建立子进程页表映射（若失败需释放 `npage` 并返回 `-E_NO_MEM`）。

## 模块四

[PROMPT]
父进程先调用 `waitpid`，子进程尚在运行。从这一步开始画出短时序，标清谁睡眠、谁唤醒，退出码何时写回、PCB 何时释放。把顺序换成子进程先退出，再推演一次父进程先退出的孤儿接管。最后用 `spin` 和 `waitkill` 解释 `yield`、时钟调度与 `kill` 的分工。

[RELY]
- 数据结构与全局变量：`current`、`initproc`、`idleproc`、`boot_pgdir_pa`、`boot_pgdir_va`、`struct proc_struct`、`struct mm_struct`。
- 宏定义与状态标志：`PROC_ZOMBIE`、`PROC_SLEEPING`、`WT_CHILD`、`WT_INTERRUPTED`、`PF_EXITING`、`E_INVAL`。
- 已有函数：`find_proc`、`schedule`、`wakeup_proc`、`lsatp`、`flush_tlb`、`exit_mmap`、`put_pgdir`、`mm_destroy`、`mm_count_dec`、`local_intr_save`/`local_intr_restore`、`panic`。

[GUARANTEE]
必须实现或修改以下函数（均位于 `kern/process/proc.c`）：
1. `int do_exit(int error_code)`
2. `int do_yield(void)`
3. `int do_kill(int pid)`

[SPECIFICATION]
1. `do_exit(int error_code)`：
   - 若 `current == idleproc` 或 `current == initproc`，立即 `panic` 拒绝退出。
   - 检查 `struct mm_struct *mm = current->mm`：若 `mm != NULL`，先执行 `lsatp(boot_pgdir_pa)` 切回内核页目录；当 `mm_count_dec(mm) == 0` 时依次调用 `exit_mmap(mm)`、`put_pgdir(mm)`、`mm_destroy(mm)` 彻底释放用户地址空间；置 `current->mm = NULL`。
   - 在关中断区间设置 `current->state = PROC_ZOMBIE`、`current->exit_code = error_code`，并完成以下处理。
     - 检查父进程 `proc = current->parent`，若 `proc->wait_state == WT_CHILD`，调用 `wakeup_proc(proc)` 唤醒父进程。
     - 遍历 `current->cptr` 链表中所有子进程，将它们的 `parent` 指针重新指向 `initproc` 并插入 `initproc->cptr` 链表头部（维护 `yptr`/`optr` 双向指针）；若其中存在处于 `PROC_ZOMBIE` 的子进程且 `initproc->wait_state == WT_CHILD`，调用 `wakeup_proc(initproc)`。
   - 调用 `schedule()` 切换至其他进程，函数末尾可加 `panic("do_exit will not return!!\n")`。
2. `do_yield(void)`：
   - 设置 `current->need_resched = 1`；返回 0（由 trap 返回路径或调度检查点触发 `schedule()`）。
3. `do_kill(int pid)`：
   - 调用 `find_proc(pid)` 查找进程 `proc`；若未找到返回 `-E_INVAL`。
   - 设置 `proc->flags |= PF_EXITING`。目标是当前进程时设置 `need_resched`，目标在睡眠时调用 `wakeup_proc`。目标在用户态返回检查或等待路径中处理退出标志。请求设置成功则返回 0。

## challenge

[PROMPT]

先把 COW 的验收写成断言。合法写缺页要区分「还有多个映射」和「只剩一条映射」，跨页写回失败时校验字节内容，禁止真正只读页升级权限。请对照 `module3.c` 和内核自测说明每条断言证明了什么，补一张共享、拆页、恢复写权限和回收的状态转换表。

[RELY]

- 映射与权限：`dup_mmap_cow`、`copy_range`、`page_insert`、`tlb_invalidate`、`PTE_COW`。
- 写入路径：`cow_store_fault`、`copy_to_user`、`make_page_writable`、`lock_mm`、`user_mem_check`。

[GUARANTEE]

1. `fork` 先为全部 VMA 预分配目标页表，再建立 COW 共享。失败时父 PTE 与引用计数保持原值。
2. 合法写缺页在引用大于 1 时拆页，在引用为 1 时复用原页。成功后保留 `epc` 并重试原指令。
3. 校验只读页拒绝、内存不足回滚、跨页写回失败以及退出时引用归零回收。

[SPECIFICATION]

- 用户态检查使用 `user/module3.c`，覆盖父子隔离、嵌套 fork、只读页拒绝和退出码写回。
- 内核态检查使用 `tools/test_module3.c`，覆盖物理页引用、单引用复用、分配失败和跨页写回。后续页检查失败时，已经私有化的前页字节仍须保持原值。
- Dirty COW 讨论聚焦防御原则，解释 VMA 权限、实际 PTE、引用和写入目标为何需要在一致的同步规则下检查。证据以本实验单核匿名页的隔离和写回测试为范围。 [用户态结果](logs/module3-qemu411/module3-qemu.log) · [内核态结果](logs/module3-qemu411/internals-qemu.log)

## 双 GDB 调试记录

对照 QEMU 4.1.1 的宿主异常分发与来宾 trapframe。宿主记录 `ecall` 的来源特权级、异常号和委派状态，来宾核对 `epc` 前进 4 字节，以及同一返回地址上的父子 `a0` 差异。TCG 指令翻译和运行时断点分别由各自的日志佐证。 [宿主 GDB](logs/dual-gdb/host-gdb.log) · [来宾 GDB](logs/dual-gdb/guest-gdb.log) · [指令日志](logs/dual-gdb/tcg-instructions.log)

## 实际问题与处理

- fork 传入 `stack=0`，按来源特权级决定是继承用户 `sp` 还是使用子进程内核栈上的现场。
- COW 写缺页使用 `tval` 定位页面，处理成功后保留 `epc`。退出码写回先完成逐页检查。
- 历史调试用 `-kernel` 取得串口输出，课程原版脚本使用初始版本。历史成绩及其复测口径见 [实验报告](report.md)。
- 宿主构建优化会影响部分 GDB 变量的可见性。实测使用 `riscv_cpu_do_interrupt` 和 `helper_sret` 的状态，与来宾 trapframe 交叉核对。
