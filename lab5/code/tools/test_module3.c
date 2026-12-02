/* 由 WSL 测试脚本注入 proc.c 临时副本，访问内部函数，不进入正式内核。 */
static void m3_destroy(struct mm_struct *mm)
{
    exit_mmap(mm);
    put_pgdir(mm);
    mm_destroy(mm);
}

static struct mm_struct *m3_empty(void)
{
    struct mm_struct *mm = mm_create();
    assert(mm != NULL && setup_pgdir(mm) == 0);
    return mm;
}

static void test_module3(void)
{
    bool intr;
    local_intr_save(intr);
    size_t baseline = nr_free_pages();
    struct mm_struct *src = m3_empty();
    assert(mm_map(src, UTEXT, 3 * PGSIZE, VM_READ | VM_WRITE, NULL) == 0);
    assert(mm_map(src, UTEXT + PTSIZE, PGSIZE, VM_READ | VM_EXEC, NULL) == 0);
    struct Page *rw = pgdir_alloc_page(src->pgdir, UTEXT, PTE_U | PTE_R | PTE_W | PTE_A | PTE_D);
    struct Page *ro = pgdir_alloc_page(src->pgdir, UTEXT + PTSIZE, PTE_U | PTE_R | PTE_X | PTE_A);
    assert(rw && ro);
    memset(page2kva(rw), 0x5a, PGSIZE);
    memset(page2kva(ro), 0x36, PGSIZE);
    pte_t original = *get_pte(src->pgdir, UTEXT, 0);
    for (int cow = 0; cow <= 1; cow++)
    {
        // 不同内存预算覆盖中间页表、物理页和多 VMA 中途失败。
        for (int budget = 0; budget < 8; budget++)
        {
            cprintf("[Module C] allocation budget cow=%d pages=%d\n", cow, budget);
            size_t before = nr_free_pages();
            struct mm_struct *dst = m3_empty();
            struct Page *held = NULL;
            while (nr_free_pages() > budget)
            {
                struct Page *p = alloc_page();
                assert(p != NULL);
                *(struct Page **)page2kva(p) = held;
                held = p;
            }
            int ret = cow ? dup_mmap_cow(dst, src) : dup_mmap(dst, src);
            assert(ret == 0 || ret == -E_NO_MEM);
            if (ret != 0)
            {
                assert(*get_pte(src->pgdir, UTEXT, 0) == original);
            }
            m3_destroy(dst);
            while (held)
            {
                struct Page *next = *(struct Page **)page2kva(held);
                free_page(held); held = next;
            }
            assert(page_ref(rw) == 1 && page_ref(ro) == 1);
            // 测试完成后恢复父页，便于下一轮独立检查失败原子性。
            assert(page_insert(src->pgdir, rw, UTEXT, original & 0x3ff) == 0);
            assert(nr_free_pages() == before);
        }
    }
    cprintf("[Module C] ordinary and COW allocation rollback PASS\n");

    struct mm_struct *dst = m3_empty(), *third = m3_empty();
    assert(dup_mmap_cow(dst, src) == 0 && dup_mmap_cow(third, dst) == 0);
    assert(page_ref(rw) == 3 && page_ref(ro) == 3);
    pte_t pte = *get_pte(src->pgdir, UTEXT, 0);
    assert((pte & PTE_COW) && !(pte & PTE_W));
    assert(*get_pte(dst->pgdir, UTEXT, 0) == pte);
    assert(*get_pte(third->pgdir, UTEXT, 0) == pte);
    pte = *get_pte(dst->pgdir, UTEXT + PTSIZE, 0);
    assert((pte & PTE_X) && !(pte & (PTE_W | PTE_COW)));
    assert(get_page(dst->pgdir, UTEXT + PGSIZE, NULL) == NULL);
    struct mm_struct *deep = m3_empty();
    assert(dup_mmap(deep, src) == 0);
    struct Page *copy = get_page(deep->pgdir, UTEXT, NULL);
    assert(copy != rw && memcmp(page2kva(copy), page2kva(rw), PGSIZE) == 0);
    pte = *get_pte(deep->pgdir, UTEXT, 0);
    assert((pte & PTE_W) && !(pte & PTE_COW));
    *(char *)page2kva(copy) = 1;
    assert(*(char *)page2kva(rw) == 0x5a);
    m3_destroy(deep);
    pte_t shared = *get_pte(dst->pgdir, UTEXT, 0);
    struct Page *held = NULL;
    while (nr_free_pages() != 0)
    {
        struct Page *p = alloc_page();
        assert(p != NULL);
        *(struct Page **)page2kva(p) = held;
        held = p;
    }
    assert(cow_store_fault(dst, UTEXT + 1) == -E_NO_MEM);
    assert(*get_pte(dst->pgdir, UTEXT, 0) == shared && page_ref(rw) == 3);
    while (held != NULL)
    {
        struct Page *next = *(struct Page **)page2kva(held);
        free_page(held);
        held = next;
    }

    assert(cow_store_fault(dst, UTEXT + PTSIZE) == -E_FAULT);
    assert(cow_store_fault(dst, UTEXT + PGSIZE) == -E_FAULT);
    assert(cow_store_fault(dst, UTEXT + 1) == 0);
    copy = get_page(dst->pgdir, UTEXT, NULL);
    pte = *get_pte(dst->pgdir, UTEXT, 0);
    assert(copy != rw && page_ref(rw) == 2 && page_ref(copy) == 1);
    assert((pte & PTE_W) && !(pte & PTE_COW));
    assert(memcmp(page2kva(copy), page2kva(rw), PGSIZE) == 0);

    // The VMA covers both pages, but the second page is unmapped.
    unsigned char bytes[] = {0x12, 0x34};
    uintptr_t split = UTEXT + PGSIZE - 1;
    assert(user_mem_check(third, split, sizeof(bytes), 1));
    uintptr_t saved_satp = read_csr(satp);
    lsatp(PADDR(third->pgdir));
    flush_tlb();
    assert(!copy_to_user(third, (void *)split, bytes, sizeof(bytes)));
    write_csr(satp, saved_satp);
    flush_tlb();
    struct Page *first = get_page(third->pgdir, split, NULL);
    assert(first != NULL && ((unsigned char *)page2kva(first))[PGSIZE - 1] == 0x5a);
    assert(((unsigned char *)page2kva(rw))[PGSIZE - 1] == 0x5a);
    assert(get_page(third->pgdir, split + 1, NULL) == NULL);
    cprintf("[Module C] COW cross-page copyout rejects partial writes PASS\n");

    m3_destroy(third); m3_destroy(dst);
    assert(page_ref(rw) == 1 && page_ref(ro) == 1);
    cprintf("[Module C] COW sharing permissions repeated fork and teardown PASS\n");

    size_t before_fault = nr_free_pages();
    assert(cow_store_fault(src, UTEXT) == 0);
    assert(get_page(src->pgdir, UTEXT, NULL) == rw && nr_free_pages() == before_fault);
    assert((*get_pte(src->pgdir, UTEXT, 0) & (PTE_W | PTE_COW)) == PTE_W);
    cprintf("[Module C] COW write fault split reuse and allocation failure PASS\n");

    current->mm = src;
    set_mm_count(src, 1);
    struct proc_struct *child = alloc_proc();
    assert(child && copy_mm(CLONE_VM, child) == 0);
    assert(child->mm == src && child->pgdir == (uintptr_t)src->pgdir && mm_count(src) == 2);
    mm_count_dec(src); kfree(child);
    child = alloc_proc();
    assert(child && copy_mm(0, child) == 0);
    assert(child->mm != src && mm_count(child->mm) == 1);
    mm_count_dec(child->mm); m3_destroy(child->mm); kfree(child);
    int processes = nr_process;
    struct trapframe frame = *current->tf;
    frame.status &= ~SSTATUS_SPP;
    frame.gpr.sp = USTACKTOP - 64;
    frame.epc = UTEXT;
    struct proc_struct *old_child = current->cptr;
    nr_process = MAX_PROCESS;
    assert(do_fork(0, 0, &frame) == -E_NO_FREE_PROC);
    nr_process = processes;
    for (int budget = 0; budget < 13; budget++)
    {
        size_t before = nr_free_pages();
        struct Page *held = NULL;
        while (nr_free_pages() > budget)
        {
            struct Page *p = alloc_page();
            assert(p != NULL);
            *(struct Page **)page2kva(p) = held; held = p;
        }
        int pid = do_fork(0, 0, &frame);
        if (pid > 0)
        {
            // 中断关闭，子进程尚未被调度；检查发布状态后由测试回收。
            child = find_proc(pid);
            assert(child && child->parent == current && child->state == PROC_RUNNABLE);
            assert(child->tf->gpr.a0 == 0 && child->tf->gpr.sp == frame.gpr.sp);
            assert(child->tf->epc == frame.epc && child->mm != src);
            unhash_proc(child); remove_links(child);
            mm_count_dec(child->mm); m3_destroy(child->mm);
            put_kstack(child); kfree(child);
        }
        else
            assert(pid == -E_NO_MEM);
        assert(nr_process == processes && current->cptr == old_child);
        while (held)
        {
            struct Page *next = *(struct Page **)page2kva(held);
            free_page(held); held = next;
        }
        assert(nr_free_pages() == before && mm_count(src) == 1);
    }
    cprintf("[Module C] do_fork context limits and allocation rollback PASS\n");
    current->mm = NULL;
    mm_count_dec(src); m3_destroy(src);
    assert(nr_free_pages() == baseline);
    local_intr_restore(intr);
    cprintf("[Module C] copy_mm references and full memory recovery PASS\n");
}
