/*! @file memory.c
    @brief Physical and virtual memory manager
    @copyright Copyright (c) 2024-2025 University of Illinois
    @license SPDX-License-identifier: NCSA

*/

#ifdef MEMORY_TRACE
#define TRACE
#endif

#ifdef MEMORY_DEBUG
#define DEBUG
#endif

#include "memory.h"

#include "conf.h"
#include "console.h"
#include "error.h"
#include "heap.h"
#include "misc.h"
#include "process.h"
#include "riscv.h"
#include "string.h"
#include "thread.h"

// COMPILE-TIME CONFIGURATION
//

// Minimum amount of memory in the initial heap block.

#ifndef HEAP_INIT_MIN
#define HEAP_INIT_MIN 256
#endif

// INTERNAL CONSTANT DEFINITIONS
//

#define MEGA_SIZE ((1UL << 9) * PAGE_SIZE)  // megapage size
#define GIGA_SIZE ((1UL << 9) * MEGA_SIZE)  // gigapage size

#define PTE_ORDER 3 //每个 PTE 8 B（=2³）
#define PTE_CNT (1U << (PAGE_ORDER - PTE_ORDER)) //每页 512 项

#ifndef PAGING_MODE
#define PAGING_MODE RISCV_SATP_MODE_Sv39
#endif

#ifndef ROOT_LEVEL
#define ROOT_LEVEL 2
#endif

// IMPORTED GLOBAL SYMBOLS
//

// linker-provided (kernel.ld)
extern char _kimg_start[];
extern char _kimg_text_start[];
extern char _kimg_text_end[];
extern char _kimg_rodata_start[];
extern char _kimg_rodata_end[];
extern char _kimg_data_start[];
extern char _kimg_data_end[];
extern char _kimg_end[];

// EXPORTED GLOBAL VARIABLES
//

char memory_initialized = 0; //标记内存管理模块是否完成初始化，有助于调试或防止重复调用。

// INTERNAL TYPE DEFINITIONS
//

// We keep free physical pages in a linked list of _chunks_, where each chunk
// consists of several consecutive pages of memory. Initially, all free pages
// are in a single large chunk. To allocate a block of pages, we break up the
// smallest chunk on the list.

/**
 * @brief Section of consecutive physical pages. We keep free physical pages in a
 * linked list of chunks. Initially, all free pages are in a single large chunk. To
 * allocate a block of pages, we break up the smallest chunk in the list
 */
struct page_chunk { //用于管理“连续的物理页块” page_alloc() / page_free()
    struct page_chunk *next;  ///< Next page in list
    unsigned long pagecnt;    ///< Number of pages in chunk
};

/**
 * @brief RISC-V PTE. RTDC (RISC-V docs) for what each of these fields means!
 */
struct pte {
    uint64_t flags : 8; 
    uint64_t rsw : 2; 
    uint64_t ppn : 44; // physcial page number 
    uint64_t reserved : 7;
    uint64_t pbmt : 2;
    uint64_t n : 1;
};


/*
V (bit 0) Valid：该PTE有效
R (bit 1) Readable
W (bit 2) Writable
X (bit 3) Executable
U (bit 4) User可访问
G (bit 5) Global（对所有ASID共享）
A (bit 6) Accessed：硬件置位
D (bit 7) Dirty：页被写入时置位
*/


// INTERNAL MACRO DEFINITIONS
//

#define VPN(vma) ((vma) / PAGE_SIZE)
#define VPN2(vma) ((VPN(vma) >> (2 * 9)) % PTE_CNT) 
#define VPN1(vma) ((VPN(vma) >> (1 * 9)) % PTE_CNT)
#define VPN0(vma) ((VPN(vma) >> (0 * 9)) % PTE_CNT)

#define USER_ROOT_INDEX VPN2(UMEM_START_VMA)

// The following macros test is a PTE is valid, global, or a leaf. The argument
// is a struct pte (*not* a pointer to a struct pte).

#define PTE_VALID(pte) (((pte).flags & PTE_V) != 0)
#define PTE_GLOBAL(pte) (((pte).flags & PTE_G) != 0)
#define PTE_LEAF(pte) (((pte).flags & (PTE_R | PTE_W | PTE_X)) != 0)

#define PT_INDEX(lvl, vpn) \
    (((vpn) & (0x1FF << (lvl * (PAGE_ORDER - PTE_ORDER)))) >> (lvl * (PAGE_ORDER - PTE_ORDER)))
// INTERNAL FUNCTION DECLARATIONS
//

// INTERNAL FUNCTION DECLARATIONS
//

//MODE(63-60)+ASID(59-44)+PPN(43-0, root table) mtag_t sturct -> satp register 
static inline mtag_t active_space_mtag(void); // return current satp 
static inline mtag_t ptab_to_mtag(struct pte *root, unsigned int asid); //page root table+ASID, return satp
static inline struct pte *mtag_to_ptab(mtag_t mtag);//从 satp return root table addr
static inline struct pte *active_space_ptab(void); // get current root table addr

static inline void *pageptr(uintptr_t n); // page number <-> physical address
static inline uintptr_t pagenum(const void *p); 
static inline int wellformed(uintptr_t vma);//检查给定vma是否是Sv39形式


static inline struct pte leaf_pte(const void *pp, uint_fast8_t rwxug_flags); //构造一个leaf PTE，直接指向PMA
static inline struct pte ptab_pte(const struct pte *pt, uint_fast8_t g_flag);//构造一个non-leaf PTE
static inline struct pte null_pte(void); 
// INTERNAL GLOBAL VARIABLES
//

static mtag_t main_mtag; // satp 


static struct pte main_pt2[PTE_CNT] __attribute__((section(".bss.pagetable"), aligned(4096)));

static struct pte main_pt1_0x80000[PTE_CNT]
    __attribute__((section(".bss.pagetable"), aligned(4096)));

static struct pte main_pt0_0x80000[PTE_CNT]
    __attribute__((section(".bss.pagetable"), aligned(4096)));

static struct page_chunk *free_chunk_list;

// EXPORTED FUNCTION DECLARATIONS
//

void memory_init(void) {
    const void *const text_start = _kimg_text_start;
    const void *const text_end = _kimg_text_end;
    const void *const rodata_start = _kimg_rodata_start;
    const void *const rodata_end = _kimg_rodata_end;
    const void *const data_start = _kimg_data_start;

    void *heap_start;
    void *heap_end;

    uintptr_t pma; // physical memory address 
    const void *pp; // page pointer

    trace("%s()", __func__);

    assert(RAM_START == _kimg_start);

    debug("           RAM: [%p,%p): %zu MB", RAM_START, RAM_END, RAM_SIZE / 1024 / 1024);
    debug("  Kernel image: [%p,%p)", _kimg_start, _kimg_end);

    // Kernel must fit inside 2MB megapage (one level 1 PTE)

    if (MEGA_SIZE < _kimg_end - _kimg_start) panic(NULL);

    // Initialize main page table with the following direct mapping:
    //
    //         0 to RAM_START:           RW gigapages (MMIO region) [MMIO]
    // RAM_START to _kimg_end:           RX/R/RW pages based on kernel image [<=2MB]
    // _kimg_end to RAM_START+MEGA_SIZE: RW pages (heap and free page pool)
    // RAM_START+MEGA_SIZE to RAM_END:   RW megapages (free page pool)
    //
    // RAM_START = 0x80000000
    // MEGA_SIZE = 2 MB
    // GIGA_SIZE = 1 GB

    // Identity mapping of MMIO region as two gigapage mappings
    for (pma = 0; pma < RAM_START_PMA; pma += GIGA_SIZE)
        main_pt2[VPN2(pma)] = leaf_pte((void *)pma, PTE_R | PTE_W | PTE_G);

    // Third gigarange has a second-level subtable
    main_pt2[VPN2(RAM_START_PMA)] = ptab_pte(main_pt1_0x80000, PTE_G);

    // First physical megarange of RAM is mapped as individual pages with
    // permissions based on kernel image region.

    main_pt1_0x80000[VPN1(RAM_START_PMA)] = ptab_pte(main_pt0_0x80000, PTE_G);

    for (pp = text_start; pp < text_end; pp += PAGE_SIZE) {
        main_pt0_0x80000[VPN0((uintptr_t)pp)] = leaf_pte(pp, PTE_R | PTE_X | PTE_G);
    }

    for (pp = rodata_start; pp < rodata_end; pp += PAGE_SIZE) {
        main_pt0_0x80000[VPN0((uintptr_t)pp)] = leaf_pte(pp, PTE_R | PTE_G);
    }

    for (pp = data_start; pp < RAM_START + MEGA_SIZE; pp += PAGE_SIZE) {
        main_pt0_0x80000[VPN0((uintptr_t)pp)] = leaf_pte(pp, PTE_R | PTE_W | PTE_G);
    }

    // Remaining RAM mapped in 2MB megapages

    for (pp = RAM_START + MEGA_SIZE; pp < RAM_END; pp += MEGA_SIZE) {
        main_pt1_0x80000[VPN1((uintptr_t)pp)] = leaf_pte(pp, PTE_R | PTE_W | PTE_G);
    }

    // Enable paging; this part always makes me nervous.

    main_mtag = ptab_to_mtag(main_pt2, 0); // get stap from root table

    csrw_satp(main_mtag);

    // Give the memory between the end of the kernel image and the next page
    // boundary to the heap allocator, but make sure it is at least
    // HEAP_INIT_MIN bytes.

    heap_start = _kimg_end;
    heap_end = (void *)ROUND_UP((uintptr_t)heap_start, PAGE_SIZE);

    if (heap_end - heap_start < HEAP_INIT_MIN) {
        heap_end += ROUND_UP(HEAP_INIT_MIN - (heap_end - heap_start), PAGE_SIZE);
    }

    if (RAM_END < heap_end) panic("out of memory");

    // Initialize heap memory manager

    heap_init(heap_start, heap_end);

    debug("Heap allocator: [%p,%p): %zu KB free", heap_start, heap_end,
          (heap_end - heap_start) / 1024);

    // FIXME: Initialize the free chunk list here


    /*struct page_chunk { //用于管理“连续的物理页块” page_alloc() / page_free()
    struct page_chunk *next;  ///< Next page in list
    unsigned long pagecnt;    ///< Number of pages in chunk */
    // 初始化 free_chunk_list：从 heap_end 到 RAM_END 都是空闲物理页
    uintptr_t free_start = (uintptr_t)heap_end;   // heap_end 已经是 page 对齐

    if (RAM_END <= (void*)free_start) {
        panic("No free memory after heap!");
    }

    free_chunk_list = (struct page_chunk *)free_start;
    free_chunk_list->next = NULL;
    free_chunk_list->pagecnt = ((uintptr_t)RAM_END - free_start) / PAGE_SIZE;

    // Allow supervisor to access user memory. We could be more precise by only
    // enabling supervisor access to user memory when we are explicitly trying
    // to access user memory, and disable it at other times. This would catch
    // bugs that cause inadvertent access to user memory (due to bugs).

    csrs_sstatus(RISCV_SSTATUS_SUM);

    memory_initialized = 1;
}

mtag_t active_mspace(void) { return active_space_mtag(); }

mtag_t switch_mspace(mtag_t mtag) {
    mtag_t prev;

    prev = csrrw_satp(mtag);
    sfence_vma();
    return prev;
}
/**
 * Clone the active memory space into a newly allocated memory space
 * 
 * This function creates a copy of the current active memory space (page tables)
 * for use in process forking. It performs a deep copy of user-accessible pages
 * and a shallow copy of kernel pages.
 * 
 * The cloning strategy:
 * - User pages (PTE_U=1, PTE_G=0): Deep copy - allocates new physical pages
 *   and copies the content. This ensures the child process has its own copy
 *   of user memory that can be modified independently.
 * - Kernel pages (PTE_U=0 or PTE_G=1): Shallow copy - shares the same physical
 *   pages. Kernel memory is read-only for user processes and can be safely shared.
 * 
 * The function traverses the three-level page table structure (L2, L1, L0):
 * - L2 (level 2): Root page table with 512 entries
 * - L1 (level 1): Second-level page tables for 2MB megapages
 * - L0 (level 0): Third-level page tables for 4KB pages
 * 
 * After cloning, the new memory space is activated (satp is updated) and
 * TLB is flushed to ensure the new mappings are visible.
 * 
 * @return Memory tag (satp value) for the newly cloned memory space
 */
mtag_t clone_active_mspace(void) {
    struct pte* old_l2_table = active_space_ptab();
    struct pte* new_l2_table = alloc_phys_page();
    mtag_t tag = ptab_to_mtag(new_l2_table, 0);

    struct pte prev_l2_entry;
    for(size_t l2_i = 0; l2_i < 512; l2_i++){
        prev_l2_entry = old_l2_table[l2_i];
        if(!PTE_VALID(prev_l2_entry)) {
            continue;
        }
        //-------Super page--------
        if(PTE_LEAF(prev_l2_entry)) {
            if((prev_l2_entry.flags & PTE_U) && !PTE_GLOBAL(prev_l2_entry)) { // U=1, user access -> deep copy
                void* new_pg = alloc_phys_pages(GIGA_SIZE / PAGE_SIZE);
                void* old_pg = pageptr(prev_l2_entry.ppn);
                memcpy(new_pg, old_pg, GIGA_SIZE);
                new_l2_table[l2_i] = leaf_pte(new_pg, prev_l2_entry.flags);
            }

            else { // U = 0, kernel access -> shallow copy
                new_l2_table[l2_i] = prev_l2_entry;
            }
            continue;
        }
       
        // ------Non-LEAF page-------
        struct pte *old_l1 = pageptr(prev_l2_entry.ppn);
        struct pte *new_l1;
        if(prev_l2_entry.flags & PTE_U && !PTE_GLOBAL(prev_l2_entry)) { // U = 1
            new_l1 = alloc_phys_page();
            memset(new_l1, 0, PAGE_SIZE);
            new_l2_table[l2_i] = ptab_pte(new_l1, 0);
        }
        else {
            new_l2_table[l2_i] = prev_l2_entry;
            continue;
        }

        // Traverse L1
        struct pte e1;
        for(size_t l1_i = 0; l1_i < 512; l1_i++) {
            e1 = old_l1[l1_i];
            if(!PTE_VALID(e1))
                continue;
            if(PTE_LEAF(e1)){
                if((e1.flags & PTE_U) && !PTE_GLOBAL(e1)) { // U = 1
                    void* new_pg = alloc_phys_pages(MEGA_SIZE / PAGE_SIZE);
                    memcpy(new_pg, pageptr(e1.ppn), MEGA_SIZE);
                    new_l1[l1_i] = leaf_pte(new_pg, e1.flags);
                } else {
                    new_l1[l1_i] = e1;
                }
                continue;
            }

            struct pte* old_l0 = pageptr(e1.ppn);
            struct pte* new_l0;
            if ((e1.flags & PTE_U) && !PTE_GLOBAL(e1)) {
                new_l0 = alloc_phys_page();
                memset(new_l0, 0, PAGE_SIZE);
                new_l1[l1_i] = ptab_pte(new_l0, 0);
            }
            else {
                new_l1[l1_i] = e1;
                continue;
            }

            // -----traverse l0 (leaf pages)------
            for(size_t l0_i = 0; l0_i < 512; l0_i++) {
                struct pte e0 = old_l0[l0_i];
                if(!PTE_VALID(e0))
                    continue;

                if(e0.flags & PTE_U && !PTE_GLOBAL(e0)) {
                    void* new_pg = alloc_phys_page();
                    memcpy(new_pg, pageptr(e0.ppn), PAGE_SIZE);
                    new_l0[l0_i] = leaf_pte(new_pg, e0.flags);
                }
                else {
                    new_l0[l0_i] = e0;
                }
            }
        }
    }

    csrw_satp(tag);
    sfence_vma();
    return tag;
}

void reset_active_mspace(void)
{
    struct pte *pt2 = active_space_ptab();

    if (PTE_VALID(pt2[USER_ROOT_INDEX]))
    {
        struct pte *pt1 = (struct pte *)pageptr(pt2[USER_ROOT_INDEX].ppn);

        for (uint32_t i = 0; i < PTE_CNT; i++)
        {
            if (PTE_VALID(pt1[i]))
            {
                struct pte *pt0 = (struct pte *)pageptr(pt1[i].ppn);

                for (uint32_t j = 0; j < PTE_CNT; j++)
                {
                    if (PTE_VALID(pt0[j]) && !PTE_GLOBAL(pt0[j]))
                    {
                        uintptr_t vma = UMEM_START_VMA + i * PTE_CNT * PAGE_SIZE + j * PAGE_SIZE;
                        unmap_and_free_range((void *)vma, PAGE_SIZE);
                        pt0[j] = null_pte();
                    }
                }
                
                if (!PTE_GLOBAL(pt1[i]))
                {
                    free_phys_page(pt0);
                    pt1[i] = null_pte();
                }
            }
        }
        
        if (!PTE_GLOBAL(pt2[USER_ROOT_INDEX]))
        {
            free_phys_page(pt1);
            pt2[USER_ROOT_INDEX] = null_pte();
        }
    }
    sfence_vma();
}

mtag_t discard_active_mspace(void) {
    reset_active_mspace();
    switch_mspace(main_mtag);
    return main_mtag;
}

// The map_page() function maps a single page into the active address space at
// the specified address. The map_range() function maps a range of contiguous
// pages into the active address space. Note that map_page() is a special case
// of map_range(), so it can be implemented by calling map_range(). Or
// map_range() can be implemented by calling map_page() for each page in the
// range. The current implementation does the latter.

// We currently map 4K pages only. At some point it may be disirable to support
// mapping megapages and gigapages.

void *map_page(uintptr_t vma, void *pp, int rwxug_flags) {
    struct pte *root_table = active_space_ptab();
    struct pte *l1_table = NULL;
    struct pte *l0_table = NULL;

    if (PTE_VALID(root_table[VPN2(vma)])){
        l1_table = pageptr(root_table[VPN2(vma)].ppn);
        if (PTE_VALID(l1_table[VPN1(vma)])){
            l0_table = pageptr(l1_table[VPN1(vma)].ppn); 
        } else {
            l0_table = (struct pte*)alloc_phys_page();
            memset(l0_table, 0, PAGE_SIZE);
            l1_table[VPN1(vma)] = ptab_pte(l0_table, 0);
        }
    } else {
        l1_table = (struct pte*)alloc_phys_page();
        memset(l1_table, 0, PAGE_SIZE);
        root_table[VPN2(vma)] = ptab_pte(l1_table, 0);
        l0_table = (struct pte*)alloc_phys_page();
        memset(l0_table, 0, PAGE_SIZE);
        l1_table[VPN1(vma)] = ptab_pte(l0_table, 0);
    }

    l0_table[VPN0(vma)] = leaf_pte(pp, rwxug_flags);
    return (void*)vma;
}



void *map_range(uintptr_t vma, size_t size, void *pp, int rwxug_flags) {
    size = ROUND_UP(size, PAGE_SIZE);
    for(size_t i = 0; i < size  / PAGE_SIZE; i++){
        map_page(vma+PAGE_SIZE*i,(char*)pp+PAGE_SIZE*i,rwxug_flags);
    }

    return (void *)vma;
}

void *alloc_and_map_range(uintptr_t vma, size_t size, int rwxug_flags) {
    void * pp = alloc_phys_pages(ROUND_UP(size,PAGE_SIZE)/PAGE_SIZE);
    if (pp == NULL) return NULL;
    return map_range(vma, size, pp, rwxug_flags);
}

void set_range_flags(const void *vp, size_t size, int rwxug_flags) {
    size = ROUND_UP(size, PAGE_SIZE);
    struct pte *root_table = active_space_ptab();
    
    struct pte *l1_table;
    struct pte *l0_table = NULL;
    uintptr_t vp_addr = (uintptr_t)vp;
    size_t num_pages = ROUND_UP(size, PAGE_SIZE) / PAGE_SIZE;
    for (size_t i = 0; i < num_pages; i++){
        uintptr_t vaddr = vp_addr + i * PAGE_SIZE;
        uint64_t vpn2 = VPN2(vaddr);
        if(PTE_VALID(root_table[vpn2])){
            uint64_t ppn2 = root_table[vpn2].ppn;
            if (ppn2 >= (RAM_END_PMA >> PAGE_ORDER)) continue;
            l1_table = pageptr(ppn2);
            uint64_t vpn1 = VPN1(vaddr);
            if(PTE_VALID(l1_table[vpn1])){
                uint64_t ppn1 = l1_table[vpn1].ppn;
                if (ppn1 >= (RAM_END_PMA >> PAGE_ORDER)) continue;
                l0_table = pageptr(ppn1);
                uint64_t vpn0 = VPN0(vaddr);
                if(PTE_VALID(l0_table[vpn0])){
                    uint64_t ppn0 = l0_table[vpn0].ppn;
                    if (ppn0 >= (RAM_END_PMA >> PAGE_ORDER)) continue;
                    l0_table[vpn0].flags = rwxug_flags;
                }
            }
        }
    }

    sfence_vma();
}
void unmap_and_free_range(void *vp, size_t size) {
    struct pte *root_table = active_space_ptab();
    
    struct pte *l1_table, *l0_table = NULL;
    for (size_t i = 0; i < ROUND_UP(size, PAGE_SIZE) / PAGE_SIZE; i++) {
        if(PTE_VALID(root_table[VPN2((uintptr_t)vp + i * PAGE_SIZE)])) {
            uint64_t ppn2 = root_table[VPN2((uintptr_t)vp + i * PAGE_SIZE)].ppn;
            if (ppn2 >= (RAM_END_PMA >> PAGE_ORDER)) continue;
            l1_table = pageptr(ppn2);
            if(PTE_VALID(l1_table[VPN1((uintptr_t)vp + i * PAGE_SIZE)])) {
                uint64_t ppn1 = l1_table[VPN1((uintptr_t)vp + i * PAGE_SIZE)].ppn;
                if (ppn1 >= (RAM_END_PMA >> PAGE_ORDER)) continue;
                l0_table = pageptr(ppn1);
                if(PTE_VALID(l0_table[VPN0((uintptr_t)vp + i * PAGE_SIZE)])) {
                    uint64_t ppn0 = l0_table[VPN0((uintptr_t)vp + i * PAGE_SIZE)].ppn;
                    if (ppn0 >= (RAM_END_PMA >> PAGE_ORDER)) continue;
                    free_phys_page(pageptr(ppn0));
                    l0_table[VPN0((uintptr_t)vp + i * PAGE_SIZE)] = null_pte();
                }
            }
        }
    }

    sfence_vma();
}

int validate_vptr(const void *vp, size_t len, int rwxug_flags) {
    uintptr_t va = (uintptr_t)vp;
    if(va < UMEM_START_VMA || va >= UMEM_END_VMA) return -EINVAL;
    if(!wellformed(va) || (va + len) <= va) return -EINVAL;

    struct pte* root_table = active_space_ptab();
    int ret = 0;

    for(uintptr_t page = ROUND_DOWN(va, PAGE_SIZE); page < ROUND_UP(va + len, PAGE_SIZE); page += PAGE_SIZE) {
        struct pte entry = root_table[VPN2(page)];
        if(!PTE_VALID(entry) || PTE_LEAF(entry)) { ret = -EINVAL; break; }
        uint64_t ppn2 = entry.ppn;
        if (ppn2 >= (RAM_END_PMA >> PAGE_ORDER)) { ret = -EINVAL; break; }
        struct pte* l1_table = pageptr(ppn2);
        entry = l1_table[VPN1(page)];
        if(!PTE_VALID(entry) || PTE_LEAF(entry)) { ret = -EINVAL; break; }
        uint64_t ppn1 = entry.ppn;
        if (ppn1 >= (RAM_END_PMA >> PAGE_ORDER)) { ret = -EINVAL; break; }
        struct pte* l0_table = pageptr(ppn1);
        entry = l0_table[VPN0(page)];
        if(!PTE_VALID(entry) || !PTE_LEAF(entry) || (entry.flags & rwxug_flags) != rwxug_flags) {
            ret = -EINVAL;
            break;
        }
    }
    return ret;
}

int validate_vstr(const char *vs, int rug_flags) {
    int page_i = 0;
    int char_i = 0;
    const char* curr = vs;

    while(*curr != '\0') {
        char_i++;
        if(char_i % PAGE_SIZE == 0) {
            page_i++;
            char_i = 0;
        }
        uintptr_t vs_addr = (uintptr_t)vs;
        int result = validate_vptr((void*)(ROUND_DOWN(vs_addr, PAGE_SIZE) + page_i*PAGE_SIZE), PAGE_SIZE, rug_flags);
        if(result < 0) {
            return result;
        }      
        curr++;
    }
   
    return 0;
}

void *alloc_phys_page(void) {
    return alloc_phys_pages(1);
}

void free_phys_page(void *pp) {
    return free_phys_pages(pp,1);
}

void * alloc_phys_pages(unsigned int cnt) {
    if (!memory_initialized) {
        return NULL;
    }

    struct page_chunk *best_fit = NULL;
    struct page_chunk *best_fit_prev = NULL;

    struct page_chunk *prev = NULL;
    struct page_chunk *curr = free_chunk_list;

    while (curr) {
        if (curr->pagecnt >= cnt) {
            if (!best_fit || curr->pagecnt < best_fit->pagecnt) {
                best_fit = curr;
                best_fit_prev = prev;

                if (curr->pagecnt == cnt)
                    break;
            }
        }
        prev = curr;
        curr = curr->next;
    }

    if (!best_fit) {
        return NULL;
    }

    void *result;

    if (best_fit->pagecnt == cnt) {
        // 整块拿走
        result = (void *)best_fit;

        if (best_fit_prev) {
            best_fit_prev->next = best_fit->next;
        } else {
            free_chunk_list = best_fit->next;
        }
    } else {
        // 从块尾部切 cnt 页
        result = (void *)((uintptr_t)best_fit + PAGE_SIZE * (best_fit->pagecnt - cnt));
        best_fit->pagecnt -= cnt;
    }

    // 为安全起见，可以清零（页表 / 用户页都不怕被旧数据污染）
    memset(result, 0, PAGE_SIZE * cnt);

    return result;
}

void free_phys_pages(void *pp, unsigned int cnt) {
    struct page_chunk * new_page = pp;
    new_page->next = free_chunk_list;
    new_page->pagecnt = cnt;
    free_chunk_list = new_page;
}

unsigned long free_phys_page_count(void) {
    unsigned long cnt = 0;
    struct page_chunk * curr = free_chunk_list;
    while(curr){
        cnt += curr->pagecnt;
        curr = curr -> next;
    }
    return cnt;
}

int handle_umode_page_fault(struct trap_frame *tfr, uintptr_t vma) {
    // If the vma is within in the user space
    kprintf("page fault !!!!!!!! in memory \n");
    if(vma <= UMEM_END_VMA && vma >= UMEM_START_VMA) {
        // 1. allocate one physical page and clear the page
        void* pp = alloc_phys_page();
        if(!pp) return 0;

        // 2. 建立U-mode可访问的映射
        int flags = PTE_R | PTE_W | PTE_U;
        if(map_page(ROUND_DOWN(vma, PAGE_SIZE), pp, flags) == NULL) {
            free_phys_page(pp);
            return 0;
        }  
        return 1;    
    }
    else {
        panic("required virtual address is out of bound");
        return 0;
    }
}

/**
 * @brief Reads satp to retrieve tag for active memory space
 * @return Tag for active memory space
 */
mtag_t active_space_mtag(void) { return csrr_satp(); }

/**
 * @brief Constructs tag from page table address and address space identifier
 * @param ptab Pointer to page table to use in tag
 * @param asid Address space identifier to use in tag
 * @return Memory tag formed from paging mode, page table address, and ASID
 */
static inline mtag_t ptab_to_mtag(struct pte *ptab, unsigned int asid) {
    return (((unsigned long)PAGING_MODE << RISCV_SATP_MODE_shift) |
            ((unsigned long)asid << RISCV_SATP_ASID_shift) | pagenum(ptab) << RISCV_SATP_PPN_shift);
}

/**
 * @brief Retrives a page table address from a tag
 * @param mtag Tag to extract page table address from
 * @return Pointer to page table retrieved from tag
 */
static inline struct pte *mtag_to_ptab(mtag_t mtag) { return (struct pte *)((mtag << 20) >> 8); }

/**
 * @brief Returns the address of the page table corresponding to the active memory space
 * @return Pointer to page table extracted from active memory space tag
 */
static inline struct pte *active_space_ptab(void) { return mtag_to_ptab(active_space_mtag()); }

/**
 * @brief Constructs a physical pointer from a physical page number
 * @param n Physical page number to derive physical pointer from
 * @return Pointer to memory corresponding to physical page
 */
static inline void *pageptr(uintptr_t n) { return (void *)(n << PAGE_ORDER); }

/**
 * @brief Constructs a physical page number from a pointer
 * @param p Pointer to derive physical page number from
 * @return Physical page number corresponding to pointer
 */
static inline unsigned long pagenum(const void *p) { return (unsigned long)p >> PAGE_ORDER; }

/**
 * @brief Checks if bits 63:38 of passed virtual memory address are all 1 or all 0
 * @param vma Virtual memory address to check well-formedness of
 * @return 1 if pointer is well-formed, 0 otherwise
 */
static inline int wellformed(uintptr_t vma) {
    // Address bits 63:38 must be all 0 or all 1
    uintptr_t const bits = (intptr_t)vma >> 38;
    return (!bits || !(bits + 1));
}

/**
 * @brief Constructs a page table entry corresponding to a leaf
 * @details For our purposes, a leaf PTE has the A, D, and V flags set
 * @param pp Physical address to set physical page number of PTE from
 * @param rwxug_flags Flags to set on PTE
 * @return PTE initialized with proper flags and PPN
 */
static inline struct pte leaf_pte(const void *pp, uint_fast8_t rwxug_flags) {
    return (struct pte){.flags = rwxug_flags | PTE_A | PTE_D | PTE_V, .ppn = pagenum(pp)};
}

/**
 * @brief Constructs a page table entry corresponding to a page table
 * @param pt Physical address to set physical page number of PTE from
 * @param g_flag Flags to set on PTE (should either be G flag or nothing)
 * @return PTE initialized with proper flags and PPN
 */
static inline struct pte ptab_pte(const struct pte *pt, uint_fast8_t g_flag) {
    return (struct pte){.flags = g_flag | PTE_V, .ppn = pagenum(pt)};
}

/**
 * @brief Returns an empty pte
 * @return An empty pte
 */
static inline struct pte null_pte(void) { return (struct pte){}; }