/* 仅由 check_module2.py 注入临时副本，正常内核不包含这些测试。 */
struct module2_image {
    struct elfhdr elf;
    struct proghdr ph[2];
    unsigned char bytes[32];
};

static void module2_bad_elf(struct module2_image *image, size_t size)
{
    size_t free_store = nr_free_pages();
    assert(load_icode((unsigned char *)image, size) == -E_INVAL_ELF);
    assert(current->mm == NULL && current->pgdir == (uintptr_t)boot_pgdir_va);
    assert(nr_free_pages() == free_store);
}

static int module2_child(void *arg)
{
    return (int)(uintptr_t)arg;
}

static int module2_orphan_parent(void *arg)
{
    assert(kernel_thread(module2_child, (void *)31, 0) > 0);
    schedule(); // 一个已经退出的子进程和一个尚未运行的子进程同时被托管。
    assert(kernel_thread(module2_child, (void *)32, 0) > 0);
    return 30;
}

static void test_module2(void)
{
    struct module2_image good;
    memset(&good, 0, sizeof(good));
    good.elf.e_magic = ELF_MAGIC;
    good.elf.e_elf[0] = 2;
    good.elf.e_elf[1] = good.elf.e_elf[2] = 1;
    good.elf.e_type = 2;
    good.elf.e_machine = 243;
    good.elf.e_version = 1;
    good.elf.e_ehsize = sizeof(struct elfhdr);
    good.elf.e_phoff = offsetof(struct module2_image, ph);
    good.elf.e_phentsize = sizeof(struct proghdr);
    good.elf.e_phnum = 2;
    good.elf.e_entry = UTEXT + 35;
    good.ph[0].p_type = good.ph[1].p_type = ELF_PT_LOAD;
    good.ph[0].p_va = good.elf.e_entry;
    good.ph[0].p_offset = offsetof(struct module2_image, bytes);
    good.ph[0].p_filesz = 17;
    good.ph[0].p_memsz = PTSIZE + PGSIZE;
    good.ph[0].p_flags = ELF_PF_R | ELF_PF_X;
    good.ph[0].p_align = 1;
    good.ph[1].p_va = UTEXT + 4 * PTSIZE + 7;
    good.ph[1].p_offset = good.ph[0].p_offset + 17;
    good.ph[1].p_filesz = 3;
    good.ph[1].p_memsz = PGSIZE;
    good.ph[1].p_flags = ELF_PF_R | ELF_PF_W;
    good.ph[1].p_align = 1;
    memset(good.bytes, 0x5a, sizeof(good.bytes));

    bool intr_flag;
    local_intr_save(intr_flag);
    struct module2_image image = good;
    module2_bad_elf(&image, sizeof(struct elfhdr) - 1);
    image.elf.e_magic = 0; module2_bad_elf(&image, sizeof(image));
    image = good; image.elf.e_elf[0] = 1; module2_bad_elf(&image, sizeof(image));
    image = good; image.elf.e_phoff = (uint64_t)-1; module2_bad_elf(&image, sizeof(image));
    image = good; image.ph[1].p_filesz = image.ph[1].p_memsz + 1;
    module2_bad_elf(&image, sizeof(image));
    image = good; image.ph[1].p_offset = sizeof(image);
    module2_bad_elf(&image, sizeof(image));
    image = good; image.ph[1].p_va = (uintptr_t)-PGSIZE;
    module2_bad_elf(&image, sizeof(image));
    image = good; image.ph[1].p_va = USTACKTOP - PGSIZE;
    module2_bad_elf(&image, sizeof(image));
    image = good; image.ph[1].p_align = 3; module2_bad_elf(&image, sizeof(image));
    image = good; image.ph[1].p_va = UTEXT;
    module2_bad_elf(&image, sizeof(image));
    image = good; image.elf.e_entry = image.ph[1].p_va;
    module2_bad_elf(&image, sizeof(image));
    cprintf("[Module B] ELF rejection and cleanup PASS\n");

    size_t free_store = nr_free_pages();
    struct trapframe saved_tf = *current->tf;
    assert(load_icode((unsigned char *)&good, sizeof(good)) == 0);
    struct mm_struct *mm = current->mm;
    assert(mm != NULL && mm_count(mm) == 1);
    assert(current->tf->epc == good.elf.e_entry && current->tf->gpr.sp == USTACKTOP);
    assert(!(current->tf->status & SSTATUS_SPP));
    assert(current->tf->status & SSTATUS_SPIE);
    pte_t *pte;
    struct Page *page = get_page(mm->pgdir, good.ph[0].p_va, &pte);
    assert(page != NULL && (*pte & (PTE_U | PTE_R | PTE_X)) == (PTE_U | PTE_R | PTE_X));
    assert(!(*pte & PTE_W));
    unsigned char *bytes = page2kva(page);
    assert(bytes[0] == 0 && memcmp(bytes + 35, good.bytes, 17) == 0 && bytes[52] == 0);
    page = get_page(mm->pgdir, UTEXT + PTSIZE, NULL);
    assert(page != NULL);
    bytes = page2kva(page);
    for (size_t i = 0; i < PGSIZE; i++) { assert(bytes[i] == 0); }
    page = get_page(mm->pgdir, good.ph[1].p_va, &pte);
    assert(page != NULL && (*pte & (PTE_U | PTE_R | PTE_W)) == (PTE_U | PTE_R | PTE_W));
    assert(!(*pte & PTE_X));
    assert(memcmp((char *)page2kva(page) + 7, good.bytes + 17, 3) == 0);
    assert(get_page(mm->pgdir, USTACKTOP - USTACKSIZE, NULL) == NULL);
    assert(get_page(mm->pgdir, USTACKTOP - USTACKSIZE + PGSIZE, NULL) != NULL);
    assert(get_page(mm->pgdir, USTACKTOP - PGSIZE, NULL) != NULL);
    lsatp(boot_pgdir_pa);
    flush_tlb();
    current->mm = NULL;
    current->pgdir = (uintptr_t)boot_pgdir_va;
    assert(mm_count_dec(mm) == 0);
    exit_mmap(mm);
    put_pgdir(mm);
    mm_destroy(mm);
    *current->tf = saved_tf;
    assert(nr_free_pages() == free_store);
    cprintf("[Module B] ELF data BSS permissions stack and teardown PASS\n");

    // 留下少量空闲页，让装载在创建部分映射后失败，验证完整回滚。
    struct Page *held = NULL, *page_next;
    while (nr_free_pages() > 12 && (page = alloc_page()) != NULL)
    {
        *(struct Page **)page2kva(page) = held;
        held = page;
    }
    size_t limited_free = nr_free_pages();
    assert(load_icode((unsigned char *)&good, sizeof(good)) == -E_NO_MEM);
    assert(current->mm == NULL && nr_free_pages() == limited_free);
    while (held != NULL)
    {
        page_next = *(struct Page **)page2kva(held);
        free_page(held);
        held = page_next;
    }
    assert(nr_free_pages() == free_store);
    local_intr_restore(intr_flag);
    cprintf("[Module B] ELF out-of-memory rollback PASS\n");

    int status = -1;
    int pid = kernel_thread(module2_child, (void *)42, 0);
    assert(pid > 0);
    // 子进程尚未运行：覆盖父进程先睡眠、子进程退出后唤醒的路径。
    assert(do_wait(pid, &status) == 0 && status == 42 && find_proc(pid) == NULL);
    pid = kernel_thread(module2_child, (void *)17, 0);
    assert(pid > 0);
    schedule();
    assert(find_proc(pid)->state == PROC_ZOMBIE);
    assert(do_wait(pid, (int *)0x1000) == -E_INVAL);
    assert(do_wait(0, &status) == 0 && status == 17 && find_proc(pid) == NULL);
    assert(do_wait(0, NULL) == -E_BAD_PROC);
    assert(do_wait(-1, NULL) == -E_BAD_PROC);
    pid = kernel_thread(module2_orphan_parent, NULL, 0);
    assert(pid > 0 && do_wait(pid, &status) == 0 && status == 30);
    int status2;
    assert(do_wait(0, &status) == 0 && do_wait(0, &status2) == 0);
    assert((status == 31 && status2 == 32) || (status == 32 && status2 == 31));
    assert(do_wait(0, NULL) == -E_BAD_PROC);
    assert(nr_free_pages() == free_store && current->cptr == NULL && nr_process == 2);
    cprintf("[Module B] wait sleep wakeup status and zombie reap PASS\n");
}
