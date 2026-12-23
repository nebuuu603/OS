#include <proc.h>
#include <kmalloc.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>
#include <riscv.h>
#include <sbi.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);
void switch_to(struct context *from, struct context *to);

// Switch the CPU to proc, keeping interrupts disabled across the transition.
void proc_run(struct proc_struct *proc)
{
    if (proc == NULL || proc == current)
    {
        return;
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    struct proc_struct *prev = current;
    current = proc;
    proc->runs++;

    uintptr_t pgdir_pa = boot_pgdir_pa;
    if (proc->pgdir != 0)
    {
        pgdir_pa = PADDR(proc->pgdir);
    }
    write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) |
                        (pgdir_pa >> RISCV_PGSHIFT));
    flush_tlb();

    if (prev != NULL)
    {
        switch_to(&prev->context, &proc->context);
    }
    local_intr_restore(intr_flag);
}

//lab6 function1-1 2411843 update alloc_proc

// Allocate a clean PCB. Kernel threads share the boot page table.
static struct proc_struct *
alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(struct proc_struct));
    if (proc != NULL)
    {
        memset(proc, 0, sizeof(struct proc_struct));
        proc->state = PROC_UNINIT;
        proc->pid = -1;
        // lab5：退出码、等待状态和亲属指针从零开始，僵尸回收依赖这些初值。
        proc->exit_code = 0;
        proc->wait_state = 0;
        proc->cptr = proc->yptr = proc->optr = NULL;
        // proc_run converts this kernel virtual address with PADDR.
        proc->pgdir = (uintptr_t)boot_pgdir_va;
        list_init(&proc->list_link);
        list_init(&proc->hash_link);
        proc->rq = NULL;
        list_init(&proc->run_link);
        proc->time_slice = 0;
        skew_heap_init(&proc->lab6_run_pool);
        proc->lab6_stride = 0;
        proc->lab6_priority = 1;
        proc->sched_burst_ms = SCHED_UNKNOWN_BURST;
    }
    return proc;
}

// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, PROC_NAME_LEN);
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}



// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}


// Build the register template consumed by kernel_thread_entry.
int
kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(struct trapframe));
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) &
                ~SSTATUS_SIE;
    // 先以 S 态进入 kernel_thread_entry，exec 成功后再准备 U 态现场。
    tf.epc = (uintptr_t)kernel_thread_entry;
    return do_fork(clone_flags | CLONE_VM, 0, &tf);
}

// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}

// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}



// copy_mm - give the new process "proc" its memory management instance
//   1. a kernel thread has current->mm == NULL, so the child inherits NULL and
//      shares the kernel address space (nothing to duplicate);
//   2. CLONE_VM threads would share the parent's mm directly;
//   3. fork 复制 VMA 和页表，共享 COW 数据页；失败时不发布半成品 mm。
static int
copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    struct mm_struct *mm = current->mm;

    if (mm == NULL)
    {
        return 0;
    }
    if (!(clone_flags & CLONE_VM))
    {
        struct mm_struct *old_mm = mm;
        int ret = -E_NO_MEM;
        if ((mm = mm_create()) == NULL)
            return ret;
        if ((ret = setup_pgdir(mm)) != 0)
            goto bad_mm;
        lock_mm(old_mm);
        ret = dup_mmap_cow(mm, old_mm);
        unlock_mm(old_mm);
        if (ret != 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            goto bad_mm;
        }
        mm_count_inc(mm);
        proc->mm = mm;
        proc->pgdir = (uintptr_t)mm->pgdir;
        return 0;
    bad_mm:
        mm_destroy(mm);
        return ret;
    }
    mm_count_inc(mm);
    proc->mm = mm;
    proc->pgdir = (uintptr_t)mm->pgdir;
    return 0;
}

// lab5 function3：成员 C，copy_mm 支持 COW fork 和 CLONE_VM 引用计数。



// lab5 功能模块二：装载 ELF，构造第一次返回用户态所需的地址空间和现场。
static int
load_icode(unsigned char *binary, size_t size)
{
    assert(current->mm == NULL);
    struct elfhdr elf;
    if (size < sizeof(elf))
    {
        return -E_INVAL_ELF;
    }
    // 用 memcpy 读取头部，避免依赖输入缓冲区的对齐方式。
    memcpy(&elf, binary, sizeof(elf));
    if (elf.e_magic != ELF_MAGIC || elf.e_elf[0] != 2 ||
        elf.e_elf[1] != 1 || elf.e_elf[2] != 1 || elf.e_type != 2 ||
        elf.e_machine != 243 || elf.e_version != 1 ||
        elf.e_ehsize != sizeof(elf) || elf.e_phentsize != sizeof(struct proghdr) ||
        elf.e_phnum == 0 || elf.e_phoff > size ||
        elf.e_phnum > (size - elf.e_phoff) / sizeof(struct proghdr))
    {
        return -E_INVAL_ELF;
    }

    int ret = -E_NO_MEM;
    struct mm_struct *mm = mm_create();
    if (mm == NULL)
    {
        return ret;
    }
    if ((ret = setup_pgdir(mm)) != 0)
    {
        goto bad_mm;
    }

    bool entry_ok = 0;
    for (size_t i = 0; i < elf.e_phnum; i++)
    {
        struct proghdr ph;
        memcpy(&ph, binary + elf.e_phoff + i * sizeof(ph), sizeof(ph));
        if (ph.p_type != ELF_PT_LOAD)
        {
            continue;
        }
        ret = -E_INVAL_ELF;
        // 先作减法形式的边界检查，防止文件偏移、虚拟地址加法溢出。
        if (ph.p_filesz > ph.p_memsz || ph.p_offset > size ||
            ph.p_filesz > size - ph.p_offset ||
            ph.p_va < USERBASE || ph.p_va >= USTACKTOP - USTACKSIZE ||
            ph.p_memsz > USTACKTOP - USTACKSIZE - ph.p_va ||
            (ph.p_align > 1 && ((ph.p_align & (ph.p_align - 1)) != 0 ||
             (ph.p_va & (ph.p_align - 1)) != (ph.p_offset & (ph.p_align - 1)))))
        {
            goto bad_mmap;
        }
        if (ph.p_memsz == 0)
        {
            continue;
        }

        uint32_t vm_flags = 0, perm = PTE_U | PTE_V | PTE_A;
        if (ph.p_flags & ELF_PF_R) { vm_flags |= VM_READ; perm |= PTE_R; }
        // RISC-V 不允许 W=1、R=0 的叶子页表项。
        if (ph.p_flags & ELF_PF_W)
        {
            vm_flags |= VM_READ | VM_WRITE;
            perm |= PTE_R | PTE_W | PTE_D;
        }
        if (ph.p_flags & ELF_PF_X) { vm_flags |= VM_EXEC; perm |= PTE_X; }
        if (vm_flags == 0)
        {
            goto bad_mmap;
        }

        uintptr_t start = ROUNDDOWN(ph.p_va, PGSIZE);
        uintptr_t end = ROUNDUP(ph.p_va + ph.p_memsz, PGSIZE);
        // 本实验的静态 ELF 各段按页分开；拒绝重叠，避免 mm_map 内部断言。
        list_entry_t *le = &mm->mmap_list;
        while ((le = list_next(le)) != &mm->mmap_list)
        {
            struct vma_struct *vma = le2vma(le, list_link);
            if (start < vma->vm_end && vma->vm_start < end)
            {
                goto bad_mmap;
            }
        }
        if ((ret = mm_map(mm, start, end - start, vm_flags, NULL)) != 0)
        {
            goto bad_mmap;
        }
        for (uintptr_t va = start; va < end; va += PGSIZE)
        {
            struct Page *page = pgdir_alloc_page(mm->pgdir, va, perm);
            if (page == NULL)
            {
                ret = -E_NO_MEM;
                goto bad_mmap;
            }
            void *kva = page2kva(page);
            // 整页清零同时处理 BSS、段首偏移和段末的不足一页部分。
            memset(kva, 0, PGSIZE);
            uintptr_t copy_start = (va < ph.p_va) ? ph.p_va : va;
            uintptr_t file_end = ph.p_va + ph.p_filesz;
            uintptr_t copy_end = (va + PGSIZE < file_end) ? va + PGSIZE : file_end;
            if (copy_start < copy_end)
            {
                memcpy((char *)kva + copy_start - va,
                       binary + ph.p_offset + copy_start - ph.p_va,
                       copy_end - copy_start);
            }
        }
        if ((ph.p_flags & ELF_PF_X) && ph.p_va <= elf.e_entry &&
            elf.e_entry < ph.p_va + ph.p_memsz)
        {
            entry_ok = 1;
        }
    }
    if (!entry_ok)
    {
        ret = -E_INVAL_ELF;
        goto bad_mmap;
    }

    if ((ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE,
                      VM_READ | VM_WRITE | VM_STACK, NULL)) != 0)
    {
        goto bad_mmap;
    }
    // 当前内核没有按需分配栈页的路径，因此预分配可用栈，最低页保留为保护页。
    for (uintptr_t va = USTACKTOP - USTACKSIZE + PGSIZE; va < USTACKTOP; va += PGSIZE)
    {
        struct Page *page = pgdir_alloc_page(mm->pgdir, va,
                            PTE_U | PTE_R | PTE_W | PTE_V | PTE_A | PTE_D);
        if (page == NULL)
        {
            ret = -E_NO_MEM;
            goto bad_mmap;
        }
        memset(page2kva(page), 0, PGSIZE);
    }

    // 全部装载成功后才向当前进程提交，失败路径始终使用内核页表。
    mm_count_inc(mm);
    current->mm = mm;
    current->pgdir = (uintptr_t)mm->pgdir;
    lsatp(PADDR(mm->pgdir));
    flush_tlb();
    asm volatile("fence.i" ::: "memory");

    struct trapframe *tf = current->tf;
    memset(tf, 0, sizeof(*tf));
    tf->gpr.sp = USTACKTOP;
    tf->epc = elf.e_entry;
    // SPP=0 使 sret 返回 U 态；SPIE=1 使返回后允许中断。
    // 保留 SUM，供后续系统调用在 S 态检查并访问合法的用户缓冲区。
    tf->status = (read_csr(sstatus) | SSTATUS_SPIE | SSTATUS_SUM) &
                 ~(SSTATUS_SPP | SSTATUS_SIE | SSTATUS_FS);
    return 0;

bad_mmap:
    exit_mmap(mm);
    put_pgdir(mm);
bad_mm:
    mm_destroy(mm);
    return ret;
}

int
do_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    struct mm_struct *old_mm = current->mm;
    char local_name[PROC_NAME_LEN + 1] = {0};
    if (len == 0 || size == 0 ||
        !user_mem_check(old_mm, (uintptr_t)name, len, 0) ||
        !user_mem_check(old_mm, (uintptr_t)binary, size, 0))
    {
        return -E_INVAL;
    }

    lock_mm(old_mm);
    memcpy(local_name, name, (len < PROC_NAME_LEN) ? len : PROC_NAME_LEN);
    unsigned char *image = binary;
    if (old_mm != NULL)
    {
        // 用户传入的 ELF 可能就在旧 mm 中，必须在销毁旧地址空间前留存副本。
        // 现有大块分配器按页阶分配，调用方先向上取整，避免得到过小的缓冲区。
        if (size > KMEMSIZE)
        {
            unlock_mm(old_mm);
            return -E_TOO_BIG;
        }
        size_t image_size = PGSIZE;
        while (image_size < size)
        {
            image_size <<= 1;
        }
        image = kmalloc(image_size);
        if (image == NULL)
        {
            unlock_mm(old_mm);
            return -E_NO_MEM;
        }
        memcpy(image, binary, size);
    }
    unlock_mm(old_mm);

    bool intr_flag;
    local_intr_save(intr_flag);
    lsatp(boot_pgdir_pa);
    flush_tlb();
    current->mm = NULL;
    current->pgdir = (uintptr_t)boot_pgdir_va;
    if (old_mm != NULL && mm_count_dec(old_mm) == 0)
    {
        exit_mmap(old_mm);
        put_pgdir(old_mm);
        mm_destroy(old_mm);
    }

    int ret = load_icode(image, size);
    if (old_mm != NULL)
    {
        kfree(image);
    }
    if (ret == 0)
    {
        set_proc_name(current, local_name);
    }
    local_intr_restore(intr_flag);
    if (ret != 0)
    {
        // 旧映像已经销毁，不能再返回其中执行；以加载错误码退出供父进程回收。
        do_exit(ret);
    }
    return ret;
}

int
do_wait(int pid, int *code_store)
{
    if (pid < 0)
    {
        return -E_BAD_PROC;
    }
    if (code_store != NULL &&
        !user_mem_check(current->mm, (uintptr_t)code_store, sizeof(int), 1))
    {
        return -E_INVAL;
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    for (;;)
    {
        struct proc_struct *child = (pid == 0) ? current->cptr : find_proc(pid);
        bool has_child = 0;
        for (; child != NULL; child = (pid == 0) ? child->optr : NULL)
        {
            if (child->parent != current)
            {
                continue;
            }
            has_child = 1;
            if (child->state == PROC_ZOMBIE)
            {
                assert(child != idleproc && child != initproc);
                if (code_store != NULL &&
                    !copy_to_user(current->mm, code_store, &child->exit_code, sizeof(child->exit_code)))
                {
                    local_intr_restore(intr_flag);
                    return -E_FAULT;
                }
                unhash_proc(child);
                remove_links(child);
                put_kstack(child);
                kfree(child);
                local_intr_restore(intr_flag);
                return 0;
            }
        }
        if (!has_child)
        {
            local_intr_restore(intr_flag);
            return -E_BAD_PROC;
        }
        if (current->flags & PF_EXITING)
        {
            local_intr_restore(intr_flag);
            do_exit(-E_KILLED);
        }
        // 检查和睡眠在同一关中断区间完成，避免子进程退出导致丢失唤醒。
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
        // 唤醒可能来自任意子进程或 kill，必须重新检查条件。
    }
}


// Place the saved frame on the child's own kernel stack.
static void
copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf)
{
    proc->tf = (struct trapframe *)(proc->kstack + KSTACKSIZE) - 1;
    *proc->tf = *tf;
    proc->tf->gpr.a0 = 0;
    proc->tf->gpr.sp = (esp != 0) ? esp :
        ((tf->status & SSTATUS_SPP) ? (uintptr_t)proc->tf : tf->gpr.sp);
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)proc->tf;
}

// do_fork - create a new kernel thread/process and make it runnable
//   1. alloc_proc: get a clean PCB, remember the parent;
//   2. setup_kstack: give it its own kernel stack;
//   3. copy_mm: share/hand over the memory management instance;
//   4. copy_thread: place the first-run trapframe/context on the new stack;
//   5. register the pid, hash entry and proc_list link atomically;
//   6. wake it up and return its pid, or a negative error code.
static int
fork_with_burst(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf,
                uint32_t burst_ms)
{
    int ret = -E_NO_FREE_PROC;
    struct proc_struct *proc;

    if (nr_process >= MAX_PROCESS)
    {
        goto fork_out;
    }

    ret = -E_NO_MEM;
    if ((proc = alloc_proc()) == NULL)
    {
        goto fork_out;
    }
    proc->parent = current;
    proc->sched_burst_ms = burst_ms;

    if (setup_kstack(proc) != 0)
    {
        goto bad_fork_cleanup_proc;
    }
    if ((ret = copy_mm(clone_flags, proc)) != 0)
    {
        goto bad_fork_cleanup_kstack;
    }
    copy_thread(proc, stack, tf);

    /* Publish the new PCB only once it is fully initialized, so no lookup can
     * observe a half-built process. */
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        proc->pid = get_pid();
        hash_proc(proc);
        set_links(proc);
    }
    local_intr_restore(intr_flag);

    /* The new thread is ready to be picked by schedule(). */
    wakeup_proc(proc);

    ret = proc->pid;

fork_out:
    return ret;

bad_fork_cleanup_kstack:
    put_kstack(proc);
bad_fork_cleanup_proc:
    kfree(proc);
    goto fork_out;
}

int
do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    return fork_with_burst(clone_flags, stack, tf, SCHED_UNKNOWN_BURST);
}

int
do_fork_with_burst(struct trapframe *tf, uint32_t burst_ms)
{
    return fork_with_burst(0, 0, tf, burst_ms == 0 ? SCHED_UNKNOWN_BURST : burst_ms);
}

// lab5 function3：成员 C，子进程 a0=0，父进程返回 PID，失败逐级回收。


int do_exit(int error_code)
{
    struct mm_struct *mm = current->mm;

    if (current == idleproc || current == initproc)
    {
        panic("cannot exit idleproc or initproc");
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    if (mm != NULL)
    {
        // 用户进程退出时先切回内核页表，不能继续使用即将释放的根页表。
        lsatp(boot_pgdir_pa);
        flush_tlb();
        current->pgdir = (uintptr_t)boot_pgdir_va;
        current->mm = NULL;
        if (mm_count_dec(mm) == 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
    }

    current->flags |= PF_EXITING;
    current->exit_code = error_code;
    current->state = PROC_ZOMBIE;
    current->wait_state = 0;
    if (current->parent != NULL &&
        (current->parent->wait_state & WT_CHILD))
    {
        wakeup_proc(current->parent);
    }
    // 与 do_wait 配套：父进程先退出时，子进程交由 init 继续等待和回收。
    while (current->cptr != NULL)
    {
        struct proc_struct *child = current->cptr;
        current->cptr = child->optr;
        if (current->cptr != NULL)
        {
            current->cptr->yptr = NULL;
        }
        child->parent = initproc;
        child->yptr = NULL;
        child->optr = initproc->cptr;
        if (initproc->cptr != NULL)
        {
            initproc->cptr->yptr = child;
        }
        initproc->cptr = child;
        if (child->state == PROC_ZOMBIE && (initproc->wait_state & WT_CHILD))
        {
            wakeup_proc(initproc);
        }
    }
    local_intr_restore(intr_flag);
    schedule();
    panic("do_exit returned");
}

int do_yield(void)
{
    current->need_resched = 1;
    return 0;
}

int do_kill(int pid)
{
    struct proc_struct *proc;

    if (pid <= 0 || (proc = find_proc(pid)) == NULL)
    {
        return -E_INVAL;
    }
    proc->flags |= PF_EXITING;
    if (proc == current)
    {
        proc->need_resched = 1;
    }
    else if (proc->state == PROC_SLEEPING)
    {
        wakeup_proc(proc);
    }
    return 0;
}

#define __KERNEL_EXECVE(name, binary, size) ({           \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, binary, (size_t)(size));         \
})

#define KERNEL_EXECVE(x) ({                                    \
    extern unsigned char _binary_obj___user_##x##_out_start[], \
        _binary_obj___user_##x##_out_size[];                   \
    __KERNEL_EXECVE(#x, _binary_obj___user_##x##_out_start,    \
                    _binary_obj___user_##x##_out_size);        \
})

#define __KERNEL_EXECVE2(x, xstart, xsize) ({   \
    extern unsigned char xstart[], xsize[];     \
    __KERNEL_EXECVE(#x, xstart, (size_t)xsize); \
})

#define KERNEL_EXECVE2(x, xstart, xsize) __KERNEL_EXECVE2(x, xstart, xsize)


static int
kernel_execve(const char *name, unsigned char *binary, size_t size)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    // 过渡线程已有位于内核栈顶的 trapframe；装载成功后直接走异常返回入口。
    // 仅调用 do_execve 然后 return 仍然会留在内核线程的调用栈上。
    int ret = do_execve(name, strlen(name), binary, size);
    if (ret == 0)
    {
        forkrets(current->tf);
        panic("kernel_execve: unexpected return");
    }
    local_intr_restore(intr_flag);
    return ret;
}

static int
user_main(void *arg)
{
#ifdef TEST
    KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    KERNEL_EXECVE(priority);
#endif
    panic("user_main: exec failed");
}

// init 是用户进程的父进程；它负责等待、回收，且必须一直保留。
static int
init_main(void *arg)
{
    size_t free_pages_store = nr_free_pages();
    int pid = kernel_thread(user_main, NULL, 0);
    if (pid <= 0)
    {
        panic("cannot create user_main: %d", pid);
    }
    int ret;
    while ((ret = do_wait(0, NULL)) == 0)
    {
        // 支持回收不止一个子进程；每次等待都重新检查子进程链。
    }
    assert(ret == -E_BAD_PROC);
    cprintf("all user-mode processes have quit.\n");
    assert(current == initproc && current->cptr == NULL);
    assert(nr_process == 2 && nr_free_pages() == free_pages_store);
    cprintf("init check memory pass.\n");
    // End the experiment only after all children have been reaped.
    sbi_shutdown();
    // init 不能返回 kernel_thread_entry，否则会尝试 do_exit(initproc)。
    for (;;)
    {
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
    }
}

// Adopt the boot execution context as idle, then create init through do_fork.
void
proc_init(void)
{
    list_init(&proc_list);
    for (int i = 0; i < HASH_LIST_SIZE; i++)
    {
        list_init(&hash_list[i]);
    }

    idleproc = alloc_proc();
    if (idleproc == NULL)
    {
        panic("cannot allocate idleproc.\n");
    }
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    set_proc_name(idleproc, "idle");
    current = idleproc;
    nr_process++;

    int pid = kernel_thread(init_main, "Hello world!!", 0);
    if (pid <= 0)
    {
        panic("cannot create initproc: %d.\n", pid);
    }
    initproc = find_proc(pid);
    assert(initproc != NULL && initproc->pid == 1);
    set_proc_name(initproc, "init");
}

// cpu_idle - the body of idleproc (pid 0): give up the CPU whenever the
// scheduler asks for it; otherwise just wait for the next rescheduling point.
void
cpu_idle(void)
{
    while (1)
    {
        if (current->need_resched)
        {
            schedule();
        }
    }
}

// For lab6, set the process's priority (bigger value will get more CPU time)
void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    if (priority == 0)
        current->lab6_priority = 1;
    else
        current->lab6_priority = priority;
}
