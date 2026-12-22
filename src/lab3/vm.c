/* Lab 3: the software side of the page tables, what the operating system
 * does with them. vm_map enters the mapping of one page into the tables,
 * vm_map_huge (part 3) the mapping of one huge page; the MMU of mmu.c
 * walks what they wrote.
 *
 * Who calls the functions of this file:
 *
 *   vm_map               frame/os/loader.c before the program runs (code,
 *                        data and stack), frame/os/sysbase.c while it runs
 *                        (brk and mmap)
 *   vm_map_huge          the same callers, only under mini-cpu --huge-pages
 *
 * What they use:
 *
 *   pagetable.h          pt_index, pte_read, pte_write, pte_addr, written
 *                        by you
 *   mcpu.h               mmu_cr3(), the physical address of the PML4;
 *                        alloc_phys_page(), a zeroed physical page;
 *                        PTE_PS and HUGE_PAGE_SIZE for huge pages (part 3)
 *
 * The tables are read and written through the cache, as in mmu.c: brk
 * calls vm_map while the program runs, when lines of the tables are
 * already cached, so a write with dram_ptr would not be seen by the walk.
 * Both functions only write entries. A caller that replaces an entry
 * that had PTE_P removes the old translation from the TLB itself. mcpu.h
 * has the contract of every function below.
 */
#include "mcpu.h"
#include "pagetable.h"
#include <stdint.h>

/* Map the page of va to the physical page at pa with the given
 * flags. This is software, in vm.c: the operating system builds the page
 * tables with it. Returns 0, or -1 when a new table is needed and
 * alloc_phys_page() returns 0 (memory is exhausted).
 *
 * Afterwards the tables from mmu_cr3() lead to va. An entry of levels 3
 * to 1 on the way that had no PTE_P now holds a new table, a page of
 * alloc_phys_page(), and has PTE_P, PTE_W and PTE_U: the permissions of a
 * page are those of the entry that maps it. An entry on the way that had
 * PTE_P stays as it was, so a new table is taken only where none existed.
 * The entry of level 0 holds the physical page of pa (the low 12 bits of
 * pa do not count), the flags and PTE_P, and nothing of what it held
 * before. No other entry changes.
 *
 * The callers never pass a va that a huge page holds, so no entry of
 * level 1 on the way has PTE_PS (part 3). vm_map only writes entries: a
 * caller that replaced an entry that had PTE_P calls
 * mmu_tlb_invalidate(va) afterwards.
 *
 * 47..39  PML4 index     38..30  PDPT index    29..21  PD index
 * 20..12  PT index       11..0   page offset */
int vm_map(uint64_t va, uint64_t pa, uint64_t flags) {
  uint64_t table_start = mmu_cr3();
  for (int i = 3; i > 0; --i) {
    uint64_t table_idx = pt_index(va, i);
    uint64_t entry = pte_read(table_start, table_idx);
    if (entry & PTE_P) {
      table_start = pte_addr(entry);
    } else {
      uint64_t alloc_pg = alloc_phys_page();
      if (!alloc_pg) {
        return -1;
      }
      uint64_t alloc_entry = alloc_pg | PTE_P | PTE_W | PTE_U;
      pte_write(table_start, table_idx, alloc_entry);
      table_start = pte_addr(alloc_entry);
    }
  }
  uint64_t pa_idx = pt_index(va, 0);
  pte_write(table_start, pa_idx, pte_addr(pa) | flags | PTE_P);
  return 0;
}

/* Map the huge page at va to the huge physical page at pa,
 * HUGE_PAGE_SIZE bytes, with the given flags. Returns 0, or -1 as vm_map
 * does. The callers pass va and pa that are multiples of HUGE_PAGE_SIZE,
 * and map a huge page only where no page of PAGE_SIZE bytes is mapped, so
 * the entry of level 1 holds no table of level 0. The entries of levels 3
 * and 2 on the way to va follow the rules of vm_map. The entry of level 1
 * holds pa, the flags, PTE_P and PTE_PS, and nothing of what it held
 * before. Like vm_map, it only writes entries. */
int vm_map_huge(uint64_t va, uint64_t pa, uint64_t flags) {
  uint64_t table_start = mmu_cr3();
  for (int i = 3; i > 1; --i) {
    uint64_t table_idx = pt_index(va, i);
    uint64_t entry = pte_read(table_start, table_idx);
    if (entry & PTE_P) {
      table_start = pte_addr(entry);
    } else {
      uint64_t alloc_pg = alloc_phys_page();
      if (!alloc_pg) {
        return -1;
      }
      uint64_t alloc_entry = alloc_pg | PTE_P | PTE_W | PTE_U;
      pte_write(table_start, table_idx, alloc_entry);
      table_start = pte_addr(alloc_entry);
    }
  }
  uint64_t pa_idx = pt_index(va, 1);
  pte_write(table_start, pa_idx, pte_addr(pa) | flags | PTE_P | PTE_PS);
  return 0;
}
