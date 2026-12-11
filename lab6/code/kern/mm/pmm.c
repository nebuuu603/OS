#include <default_pmm.h>
#include <defs.h>
#include <error.h>
#include <kmalloc.h>
#include <memlayout.h>
#include <mmu.h>
#include <pmm.h>
#include <proc.h>
#include <sbi.h>
#include <dtb.h>
#include <stdio.h>
#include <string.h>
#include <sync.h>
#include <vmm.h>
#include <riscv.h>

// virtual address of physical page array
struct Page *pages;
// amount of physical memory (in pages)
size_t npage = 0;
// The kernel image is mapped at VA=KERNBASE and PA=info.base
uint_t va_pa_offset;
// memory starts at 0x80000000 in RISC-V
const size_t nbase = DRAM_BASE / PGSIZE;

// virtual address of boot-time page directory
pde_t *boot_pgdir_va = NULL;
// physical address of boot-time page directory
uintptr_t boot_pgdir_pa;

// physical memory management
const struct pmm_manager *pmm_manager;

static void check_alloc_page(void);
static void check_pgdir(void);
static void check_boot_pgdir(void);

// init_pmm_manager - initialize a pmm_manager instance
static void init_pmm_manager(void)
{
    pmm_manager = &default_pmm_manager;
    cprintf("memory management: %s\n", pmm_manager->name);
    pmm_manager->init();
}

// init_memmap - call pmm->init_memmap to build Page struct for free memory
static void init_memmap(struct Page *base, size_t n)
{
    pmm_manager->init_memmap(base, n);
}

// alloc_pages - call pmm->alloc_pages to allocate a continuous n*PAGESIZE
// memory
struct Page *alloc_pages(size_t n)
{
    struct Page *page = NULL;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        page = pmm_manager->alloc_pages(n);
    }
    local_intr_restore(intr_flag);
    return page;
}

// free_pages - call pmm->free_pages to free a continuous n*PAGESIZE memory
void free_pages(struct Page *base, size_t n)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        pmm_manager->free_pages(base, n);
    }
    local_intr_restore(intr_flag);
}

// nr_free_pages - call pmm->nr_free_pages to get the size (nr*PAGESIZE)
// of current free memory
size_t nr_free_pages(void)
{
    size_t ret;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        ret = pmm_manager->nr_free_pages();
    }
    local_intr_restore(intr_flag);
    return ret;
}

// lab2
static void page_init(void) {
    extern char end[];

    uint64_t mem_base;
    uint64_t mem_size;
    uint64_t mem_end;
    uintptr_t pages_pa;
    uintptr_t free_base;
    size_t page_desc_count;
    size_t free_nr;

    /*
     * 高地址虚拟内核地址与物理地址之间的偏移：
     *
     * VA = PA + PHYSICAL_MEMORY_OFFSET
     */
    va_pa_offset = PHYSICAL_MEMORY_OFFSET;

    /*
     * 从设备树获取物理内存范围。
     * 当前 pmm 框架中的 nbase 固定以 DRAM_BASE 为起点，
     * 因此要求设备树报告的内存起点为 DRAM_BASE。
     */
    mem_base = get_memory_base();
    mem_size = get_memory_size();

    if (mem_base == 0 || mem_size == 0) {
        panic("invalid physical memory information");
    }

    if (mem_base != DRAM_BASE) {
        panic("unsupported physical memory base");
    }

    mem_end = mem_base + mem_size;

    /* 检查无符号整数加法是否溢出 */
    if (mem_end <= mem_base) {
        panic("physical memory range overflow");
    }

    /*
     * npage 表示物理内存末尾对应的物理页号。
     * 例如：
     *   mem_base = 0x80000000
     *   mem_end  = 0x88000000
     *   npage    = 0x88000
     */
    npage = PPN(mem_end);

    if (npage <= nbase) {
        panic("physical memory is smaller than DRAM base");
    }

    /*
     * end 是高地址虚拟地址。
     * Page 描述符数组放在内核镜像结束位置之后，并按页对齐。
     */
    pages = (struct Page *)ROUNDUP((uintptr_t)end, PGSIZE);

    if ((uintptr_t)pages < KERNBASE) {
        panic("invalid pages virtual address");
    }

    page_desc_count = npage - nbase;

    /*
     * 初始化所有 Page 描述符为 reserved。
     * 后面只有真正可用的物理页会交给 init_memmap()。
     */
    for (size_t i = 0; i < page_desc_count; i++) {
        pages[i].flags = 0;
        pages[i].property = 0;
        pages[i].ref = 0;
        SetPageReserved(&pages[i]);
    }

    /*
     * 将高地址虚拟地址转换为 Page 描述符数组对应的物理地址。
     */
    pages_pa = PADDR((uintptr_t)pages);

    /*
     * Page 描述符数组本身占用的物理空间也必须保留。
     * free_base 是真正可分配物理内存的起始地址。
     */
    free_base = pages_pa +
        ROUNDUP(page_desc_count * sizeof(struct Page), PGSIZE);

    if (free_base < pages_pa || free_base >= mem_end) {
        panic("no usable physical memory after page descriptors");
    }

    /*
     * 只登记完整的物理页。
     */
    free_nr = (mem_end - free_base) / PGSIZE;

    if (free_nr == 0) {
        panic("no free physical pages");
    }

    /*
     * 建立空闲物理页管理区。
     * free_base 已经是物理地址，需要转换成对应的 Page 描述符。
     */
    init_memmap(pa2page(free_base), free_nr);
}

// boot_map_segment - setup&enable the paging mechanism
// parameters
//  la:   linear address of this memory need to map (after x86 segment map)
//  size: memory size
//  pa:   physical address of this memory
//  perm: permission of this memory
static void boot_map_segment(pde_t *pgdir, uintptr_t la, size_t size,
                             uintptr_t pa, uint32_t perm)
{
    assert(PGOFF(la) == PGOFF(pa));
    size_t n = ROUNDUP(size + PGOFF(la), PGSIZE) / PGSIZE;
    la = ROUNDDOWN(la, PGSIZE);
    pa = ROUNDDOWN(pa, PGSIZE);
    for (; n > 0; n--, la += PGSIZE, pa += PGSIZE)
    {
        pte_t *ptep = get_pte(pgdir, la, 1);
        assert(ptep != NULL);
        *ptep = pte_create(pa >> PGSHIFT, PTE_V | perm);
    }
}

// boot_alloc_page - allocate one page using pmm->alloc_pages(1)
// return value: the kernel virtual address of this allocated page
// note: this function is used to get the memory for PDT(Page Directory
// Table)&PT(Page Table)
static void *boot_alloc_page(void)
{
    struct Page *p = alloc_page();
    if (p == NULL)
    {
        panic("boot_alloc_page failed.\n");
    }
    return page2kva(p);
}

// pmm_init - setup a pmm to manage physical memory, build PDT&PT to setup
// paging mechanism
//         - check the correctness of pmm & paging mechanism, print PDT&PT
void pmm_init(void)
{
    // We need to alloc/free the physical memory (granularity is 4KB or other
    // size).
    // So a framework of physical memory manager (struct pmm_manager)is defined
    // in pmm.h
    // First we should init a physical memory manager(pmm) based on the
    // framework.
    // Then pmm can alloc/free the physical memory.
    // Now the first_fit/best_fit/worst_fit/buddy_system pmm are available.
    init_pmm_manager();

    // detect physical memory space, reserve already used memory,
    // then use pmm->init_memmap to create free page list
    page_init();

    // use pmm->check to verify the correctness of the alloc/free function in a
    // pmm
    check_alloc_page();

    // create boot_pgdir, an initial page directory(Page Directory Table, PDT)
    extern char boot_page_table_sv39[];
    boot_pgdir_va = (pte_t *)boot_page_table_sv39;
    boot_pgdir_pa = PADDR(boot_pgdir_va);

    check_pgdir();

    static_assert(KERNBASE % PTSIZE == 0 && KERNTOP % PTSIZE == 0);

    // now the basic virtual memory map(see memalyout.h) is established.
    // check the correctness of the basic virtual memory map.
    check_boot_pgdir();

    kmalloc_init();
}

// get_pte - get pte and return the kernel virtual address of this pte for la
//        - if the PT contians this pte didn't exist, alloc a page for PT
// parameter:
//  pgdir:  the kernel virtual base address of PDT
//  la:     the linear address need to map
//  create: a logical value to decide if alloc a page for PT
// return vaule: the kernel virtual address of this pte
pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create)
{
    pde_t *pdep1 = &pgdir[PDX1(la)];
    if (!(*pdep1 & PTE_V))
    {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL)
        {
            return NULL;
        }
        set_page_ref(page, 1);
        uintptr_t pa = page2pa(page);
        memset(KADDR(pa), 0, PGSIZE);
        // Sv39 非叶子项的 U/A/D 位必须为零，用户权限只写入叶子项。
        *pdep1 = ptd_create(page2ppn(page));
    }

    pde_t *pdep0 = &((pde_t *)KADDR(PDE_ADDR(*pdep1)))[PDX0(la)];
    if (!(*pdep0 & PTE_V))
    {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL)
        {
            return NULL;
        }
        set_page_ref(page, 1);
        uintptr_t pa = page2pa(page);
        memset(KADDR(pa), 0, PGSIZE);
        *pdep0 = ptd_create(page2ppn(page));
    }
    return &((pte_t *)KADDR(PDE_ADDR(*pdep0)))[PTX(la)];
}

// get_page - get related Page struct for linear address la using PDT pgdir
struct Page *get_page(pde_t *pgdir, uintptr_t la, pte_t **ptep_store)
{
    pte_t *ptep = get_pte(pgdir, la, 0);
    if (ptep_store != NULL)
    {
        *ptep_store = ptep;
    }
    if (ptep != NULL && *ptep & PTE_V)
    {
        return pte2page(*ptep);
    }
    return NULL;
}

// page_remove_pte - free an Page sturct which is related linear address la
//                - and clean(invalidate) pte which is related linear address la
// note: PT is changed, so the TLB need to be invalidate
static inline void page_remove_pte(pde_t *pgdir, uintptr_t la, pte_t *ptep)
{
    if (*ptep & PTE_V)
    { //(1) check if this page table entry is
        struct Page *page =
            pte2page(*ptep); //(2) find corresponding page to pte
        page_ref_dec(page);  //(3) decrease page reference
        if (page_ref(page) ==
            0)
        { //(4) and free this page when page reference reachs 0
            free_page(page);
        }
        *ptep = 0;                 //(5) clear second page table entry
        tlb_invalidate(pgdir, la); //(6) flush tlb
    }
}

void unmap_range(pde_t *pgdir, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    do
    {
        pte_t *ptep = get_pte(pgdir, start, 0);
        if (ptep == NULL)
        {
            start = ROUNDDOWN(start + PTSIZE, PTSIZE);
            continue;
        }
        if (*ptep != 0)
        {
            page_remove_pte(pgdir, start, ptep);
        }
        start += PGSIZE;
    } while (start != 0 && start < end);
}

void exit_range(pde_t *pgdir, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    uintptr_t d1start, d0start;
    int free_pt, free_pd0;
    pde_t *pd0, *pt, pde1, pde0;
    d1start = ROUNDDOWN(start, PDSIZE);
    d0start = ROUNDDOWN(start, PTSIZE);
    do
    {
        // level 1 page directory entry
        pde1 = pgdir[PDX1(d1start)];
        // if there is a valid entry, get into level 0
        // and try to free all page tables pointed to by
        // all valid entries in level 0 page directory,
        // then try to free this level 0 page directory
        // and update level 1 entry
        if (pde1 & PTE_V)
        {
            pd0 = page2kva(pde2page(pde1));
            // try to free all page tables
            free_pd0 = 1;
            do
            {
                pde0 = pd0[PDX0(d0start)];
                if (pde0 & PTE_V)
                {
                    pt = page2kva(pde2page(pde0));
                    // try to free page table
                    free_pt = 1;
                    for (int i = 0; i < NPTEENTRY; i++)
                        if (pt[i] & PTE_V)
                        {
                            free_pt = 0;
                            break;
                        }
                    // free it only when all entry are already invalid
                    if (free_pt)
                    {
                        free_page(pde2page(pde0));
                        pd0[PDX0(d0start)] = 0;
                    }
                }
                d0start += PTSIZE;
            } while (d0start != 0 && d0start < d1start + PDSIZE && d0start < end);
            // free level 0 page directory only when all pde0s in it are already invalid
            // 必须检查整个目录：其他 VMA 可能仍占用同一目录中的其他页表。
            for (int i = 0; i < NPDEENTRY; i++)
            {
                if (pd0[i] & PTE_V)
                {
                    free_pd0 = 0;
                    break;
                }
            }
            if (free_pd0)
            {
                free_page(pde2page(pde1));
                pgdir[PDX1(d1start)] = 0;
            }
        }
        d1start += PDSIZE;
        d0start = d1start;
    } while (d1start != 0 && d1start < end);
}

// lab4
// Insert page into the page table at linear address la.
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm)
{
    pte_t *ptep = get_pte(pgdir, la, 1);
    if (ptep == NULL)
    {
        return -E_NO_MEM;
    }

    page_ref_inc(page);
    if (*ptep & PTE_V)
    {
        struct Page *old_page = pte2page(*ptep);
        if (old_page == page)
        {
            page_ref_dec(page);
            *ptep = pte_create(page2ppn(page), perm);
            tlb_invalidate(pgdir, la);
            return 0;
        }
        page_remove(pgdir, la);
    }

    *ptep = pte_create(page2ppn(page), perm);
    tlb_invalidate(pgdir, la);
    return 0;
}

// Remove the mapping at linear address la if one exists.
void page_remove(pde_t *pgdir, uintptr_t la)
{
    pte_t *ptep = get_pte(pgdir, la, 0);
    if (ptep == NULL || !(*ptep & PTE_V))
    {
        return;
    }

    struct Page *page = pte2page(*ptep);
    page_ref_dec(page);
    if (page_ref(page) == 0)
    {
        free_page(page);
    }
    *ptep = 0;
    tlb_invalidate(pgdir, la);
}

// lab5
// lab5 function3：成员 C。share=true 建立 COW，而非共享可写映射。
// 调用方负责锁住源 mm，并在失败时回收目标页表（包括空的中间页表）。
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share)
{
    assert(to != from);
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));
    // COW 修改父页权限前先完成所有可能失败的页表分配。
    if (share)
    {
        for (uintptr_t addr = start; addr < end; addr += PGSIZE)
        {
            pte_t *src = get_pte(from, addr, 0);
            if (src != NULL && (*src & PTE_V) && get_pte(to, addr, 1) == NULL)
                return -E_NO_MEM;
        }
    }
    for (uintptr_t addr = start; addr < end; addr += PGSIZE)
    {
        pte_t *src = get_pte(from, addr, 0);
        if (src == NULL || !(*src & PTE_V))
            continue; // 未映射页（含栈保护页）不复制。
        pte_t *dst = get_pte(to, addr, 1);
        if (dst == NULL)
            return -E_NO_MEM;
        assert(*dst == 0);
        uint32_t perm = *src & 0x3ff;
        struct Page *page = pte2page(*src);
        if (share)
        {
            if (perm & PTE_W)
                perm = (perm & ~PTE_W) | PTE_COW;
            // 已有 COW 标记保留，真正只读页仍不带 COW 标记。
            int ret = page_insert(to, page, addr, perm);
            assert(ret == 0); // 上面的预分配保证不再分配内存。
            *src = pte_create(page2ppn(page), perm);
            tlb_invalidate(from, addr);
        }
        else
        {
            struct Page *copy = alloc_page();
            if (copy == NULL)
                return -E_NO_MEM;
            memcpy(page2kva(copy), page2kva(page), PGSIZE);
            // 从 COW 地址空间做普通复制后，新物理页恢复原可写语义。
            if (perm & PTE_COW)
                perm = (perm | PTE_W) & ~PTE_COW;
            int ret = page_insert(to, copy, addr, perm);
            if (ret != 0)
            {
                free_page(copy);
                return ret;
            }
        }
    }
    return 0;
}



// invalidate a TLB entry, but only if the page tables being
// edited are the ones currently in use by the processor.
void tlb_invalidate(pde_t *pgdir, uintptr_t la)
{
    asm volatile("sfence.vma %0" : : "r"(la));
}

// pgdir_alloc_page - call alloc_page & page_insert functions to
//                  - allocate a page size memory & setup an addr map
//                  - pa<->la with linear address la and the PDT pgdir
struct Page *pgdir_alloc_page(pde_t *pgdir, uintptr_t la, uint32_t perm)
{
    struct Page *page = alloc_page();
    if (page != NULL)
    {
        if (page_insert(pgdir, page, la, perm) != 0)
        {
            free_page(page);
            return NULL;
        }
        // swap_map_swappable(check_mm_struct, la, page, 0);
        page->pra_vaddr = la;
        assert(page_ref(page) == 1);
        // cprintf("get No. %d  page: pra_vaddr %x, pra_link.prev %x,
        // pra_link_next %x in pgdir_alloc_page\n", (page-pages),
        // page->pra_vaddr,page->pra_page_link.prev,
        // page->pra_page_link.next);
    }

    return page;
}

static void check_alloc_page(void)
{
    pmm_manager->check();
    cprintf("check_alloc_page() succeeded!\n");
}

static void check_pgdir(void)
{
    // assert(npage <= KMEMSIZE / PGSIZE);
    // The memory starts at 2GB in RISC-V
    // so npage is always larger than KMEMSIZE / PGSIZE
    size_t nr_free_store;

    nr_free_store = nr_free_pages();

    assert(npage <= KERNTOP / PGSIZE);
    assert(boot_pgdir_va != NULL && (uint32_t)PGOFF(boot_pgdir_va) == 0);
    assert(get_page(boot_pgdir_va, 0x0, NULL) == NULL);

    struct Page *p1, *p2;
    p1 = alloc_page();
    assert(page_insert(boot_pgdir_va, p1, 0x0, 0) == 0);

    pte_t *ptep;
    assert((ptep = get_pte(boot_pgdir_va, 0x0, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert(page_ref(p1) == 1);

    ptep = (pte_t *)KADDR(PDE_ADDR(boot_pgdir_va[0]));
    ptep = (pte_t *)KADDR(PDE_ADDR(ptep[0])) + 1;
    assert(get_pte(boot_pgdir_va, PGSIZE, 0) == ptep);

    p2 = alloc_page();
    assert(page_insert(boot_pgdir_va, p2, PGSIZE, PTE_U | PTE_W) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(*ptep & PTE_U);
    assert(*ptep & PTE_W);
    assert((boot_pgdir_va[0] & (PTE_U | PTE_A | PTE_D)) == 0);
    assert(page_ref(p2) == 1);

    assert(page_insert(boot_pgdir_va, p1, PGSIZE, 0) == 0);
    assert(page_ref(p1) == 2);
    assert(page_ref(p2) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert((*ptep & PTE_U) == 0);

    page_remove(boot_pgdir_va, 0x0);
    assert(page_ref(p1) == 1);
    assert(page_ref(p2) == 0);

    page_remove(boot_pgdir_va, PGSIZE);
    assert(page_ref(p1) == 0);
    assert(page_ref(p2) == 0);

    assert(page_ref(pde2page(boot_pgdir_va[0])) == 1);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_pgdir() succeeded!\n");
}

static void check_boot_pgdir(void)
{
    size_t nr_free_store;
    pte_t *ptep;
    int i;

    nr_free_store = nr_free_pages();

    for (i = ROUNDDOWN(KERNBASE, PGSIZE); i < npage * PGSIZE; i += PGSIZE)
    {
        assert((ptep = get_pte(boot_pgdir_va, (uintptr_t)KADDR(i), 0)) != NULL);
        assert(PTE_ADDR(*ptep) == i);
    }

    assert(boot_pgdir_va[0] == 0);

    struct Page *p;
    p = alloc_page();
    assert(page_insert(boot_pgdir_va, p, 0x100, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 1);
    assert(page_insert(boot_pgdir_va, p, 0x100 + PGSIZE, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 2);

    const char *str = "ucore: Hello world!!";
    strcpy((void *)0x100, str);
    assert(strcmp((void *)0x100, (void *)(0x100 + PGSIZE)) == 0);

    *(char *)(page2kva(p) + 0x100) = '\0';
    assert(strlen((const char *)0x100) == 0);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(p);
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_boot_pgdir() succeeded!\n");
}

// perm2str - use string 'u,r,w,-' to present the permission
static const char *perm2str(int perm)
{
    static char str[4];
    str[0] = (perm & PTE_U) ? 'u' : '-';
    str[1] = 'r';
    str[2] = (perm & PTE_W) ? 'w' : '-';
    str[3] = '\0';
    return str;
}

// get_pgtable_items - In [left, right] range of PDT or PT, find a continuous
// linear addr space
//                  - (left_store*X_SIZE~right_store*X_SIZE) for PDT or PT
//                  - X_SIZE=PTSIZE=4M, if PDT; X_SIZE=PGSIZE=4K, if PT
// paramemters:
//  left:        no use ???
//  right:       the high side of table's range
//  start:       the low side of table's range
//  table:       the beginning addr of table
//  left_store:  the pointer of the high side of table's next range
//  right_store: the pointer of the low side of table's next range
//  return value: 0 - not a invalid item range, perm - a valid item range with
//  perm permission
static int get_pgtable_items(size_t left, size_t right, size_t start,
                             uintptr_t *table, size_t *left_store,
                             size_t *right_store)
{
    if (start >= right)
    {
        return 0;
    }
    while (start < right && !(table[start] & PTE_V))
    {
        start++;
    }
    if (start < right)
    {
        if (left_store != NULL)
        {
            *left_store = start;
        }
        int perm = (table[start++] & PTE_USER);
        while (start < right && (table[start] & PTE_USER) == perm)
        {
            start++;
        }
        if (right_store != NULL)
        {
            *right_store = start;
        }
        return perm;
    }
    return 0;
}

// print_pgdir - print valid leaf mappings in the current address space.
void print_pgdir(void)
{
    pde_t *pgdir = boot_pgdir_va;
    if (current != NULL && current->mm != NULL && current->mm->pgdir != NULL)
        pgdir = current->mm->pgdir;

    cprintf("-------------------- BEGIN PAGE TABLE --------------------\n");
    for (size_t d1 = 0; d1 < NPDEENTRY; d1++)
    {
        pde_t pde1 = pgdir[d1];
        if (!(pde1 & PTE_V)) continue;
        // 内核直映区使用 1 GiB 大页，叶子项不能当作下一级页表解引用。
        uintptr_t base = (uintptr_t)d1 << PDX1SHIFT;
        if (base & ((uintptr_t)1 << 38)) { base |= ~(((uintptr_t)1 << 39) - 1); }
        if (pde1 & (PTE_R | PTE_W | PTE_X))
        {
            cprintf("va [0x%016lx, 0x%016lx), pa 0x%016lx, perm %s\n",
                    base, base + PDSIZE, PTE_ADDR(pde1), perm2str(pde1));
            continue;
        }
        pte_t *pd0 = (pte_t *)KADDR(PDE_ADDR(pde1));
        for (size_t d0 = 0; d0 < NPDEENTRY; d0++)
        {
            pde_t pde0 = pd0[d0];
            if (!(pde0 & PTE_V)) continue;
            if (pde0 & (PTE_R | PTE_W | PTE_X))
            {
                uintptr_t start = base + ((uintptr_t)d0 << PDX0SHIFT);
                cprintf("va [0x%016lx, 0x%016lx), pa 0x%016lx, perm %s\n",
                        start, start + PTSIZE, PTE_ADDR(pde0), perm2str(pde0));
                continue;
            }
            pte_t *pt = (pte_t *)KADDR(PDE_ADDR(pde0));
            for (size_t t = 0; t < NPTEENTRY; t++)
            {
                pte_t pte = pt[t];
                if (!(pte & PTE_V) || !(pte & (PTE_R | PTE_W | PTE_X))) continue;
                uintptr_t start = base + ((uintptr_t)d0 << PDX0SHIFT) + (t << PTXSHIFT);
                cprintf("va [0x%016lx, 0x%016lx), pa 0x%016lx, perm %s\n",
                        start, start + PGSIZE, PTE_ADDR(pte), perm2str(pte));
            }
        }
    }
    cprintf("--------------------- END PAGE TABLE ---------------------\n");
}
