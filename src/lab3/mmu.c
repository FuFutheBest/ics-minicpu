/* Lab 3: the MMU, the hardware side of four-level page tables, with a TLB.
 *
 * The tables and their entries are laid out as pagetable.h describes. The
 * software of vm.c fills the tables, and mmu_translate walks them.
 *
 * Who calls the functions of this file:
 *
 *   mmu_translate        frame/cpu/mem.c, the memory access unit of the
 *                        CPU, once for every page an access touches:
 *                        fetches, loads and stores of the guest, and the
 *                        copies of frame/os/copy.c for the system calls;
 *                        frame/os/loader.c, to find the physical page of a
 *                        page it has mapped
 *   mmu_tlb_flush        mmu_set_cr3 (frame/cpu/cr3.c), and frame/main.c
 *                        before the program starts
 *   mmu_tlb_invalidate   software that changed an entry that had PTE_P,
 *                        as with the instruction invlpg of x86
 *
 * What they use:
 *
 *   pagetable.h          pt_index, pte_read, pte_write, pte_addr, written
 *                        by you
 *   mcpu.h               mmu_cr3(), the physical address of the PML4; the
 *                        counters tlb_hits, tlb_misses and page_faults
 *                        (frame/cpu/cr3.c); PTE_PS and HUGE_PAGE_SIZE for
 *                        huge pages (part 3)
 *
 * The tables live in guest physical memory, so a walk costs up to four
 * memory accesses. pte_read and pte_write go through the cache of lab 2
 * like any other access, which makes the cost of a TLB miss part of the
 * counts of --stats. Do not reach the tables with dram_ptr: the cache
 * holds lines of memory, so a write that bypasses the cache is not seen
 * by a read through it, and the other way round.
 *
 * The TLB is the data structure of this file: define it here, as static
 * variables. mcpu.h has the contract of every function below.
 *
 * Part 2 of the lab uses pages of PAGE_SIZE bytes only. Part 3 adds huge
 * pages: an entry of level 1 with PTE_PS maps a huge page, and the TLB
 * holds pages of both sizes. The contracts in mcpu.h say what part 3 adds.
 */
#include "mcpu.h"
#include "pagetable.h"
#include <stdint.h>

#define TLB_SIZE 64

typedef enum { INVALID, VALID, HUGE_PAGE } TLB_TYPE;

typedef struct {
  TLB_TYPE t;
  uint64_t va;
  uint64_t pte;
  uint64_t last_use;
} tlb_entry;

static tlb_entry tlb[TLB_SIZE];
static uint64_t tlb_clock;

static uint64_t va_page_start(uint64_t va) { return (va >> 12) << 12; }

static uint64_t va_huge_page_start(uint64_t va) { return (va >> 21) << 21; }

static tlb_entry *tlb_lookup(uint64_t va) {
  uint64_t page_start = va_page_start(va);
  uint64_t huge_page_start = va_huge_page_start(va);
  for (int i = 0; i < TLB_SIZE; ++i) {
    if ((tlb[i].t == VALID && tlb[i].va == page_start) ||
        (tlb[i].t == HUGE_PAGE && tlb[i].va == huge_page_start)) {
      tlb[i].last_use = tlb_clock;
      return tlb + i;
    }
  }
  return NULL;
}

static tlb_entry *tlb_victim(void) {
  tlb_entry *lru = tlb;
  for (int i = 0; i < TLB_SIZE; ++i) {
    if (tlb[i].t == INVALID) {
      return tlb + i;
    }
    if (tlb[i].last_use < lru->last_use) {
      lru = tlb + i;
    }
  }
  return lru;
}

static void tlb_fill(uint64_t va, uint64_t pte, int is_huge_page) {
  tlb_entry *e = tlb_victim();
  if (e) {
    e->t = is_huge_page ? HUGE_PAGE : VALID;
    e->va = is_huge_page ? va_huge_page_start(va) : va_page_start(va);
    e->pte = pte;
    e->last_use = tlb_clock;
  }
}

// Return -1 for no valid pa_entry
// Return 0 for written pte
static int pagetable_lookup(uint64_t va, int acc, uint64_t *pte,
                            int *is_huge_page) {
  uint64_t table_start = mmu_cr3();
  *is_huge_page = 0;
  uint64_t pa_entry;
  for (int i = 3; i > 0; --i) {
    uint64_t table_idx = pt_index(va, i);
    uint64_t entry = pte_read(table_start, table_idx);
    if (!(entry & PTE_P)) {
      return -1;
    }
    if (i == 1 && (entry & PTE_PS)) {
      *is_huge_page = 1;
      pa_entry = entry;
      break;
    }
    table_start = pte_addr(entry);
  }
  uint64_t pa_idx;
  if (!*is_huge_page) {
    pa_idx = pt_index(va, 0);
    pa_entry = pte_read(table_start, pa_idx);
  } else {
    pa_idx = pt_index(va, 1);
  }
  uint64_t res_entry = pa_entry;
  if (!(pa_entry & PTE_P)) {
    return -1;
  }
  res_entry |= PTE_A;
  if (acc == MEM_WRITE && (pa_entry & PTE_W)) {
    res_entry |= PTE_D;
  }
  if (res_entry != pa_entry) {
    pte_write(table_start, pa_idx, res_entry);
  }
  *pte = res_entry;
  return 0;
}

/* Empty the TLB, pages of both sizes. Writing CR3 calls it
 * (mmu_set_cr3), and so does software that changed the entries of
 * several pages that had PTE_P, once for all of them. frame/main.c calls
 * it after loading the program, so that the program starts with an empty
 * TLB. */
void mmu_tlb_flush(void) {
  for (int i = 0; i < TLB_SIZE; ++i) {
    tlb[i].t = INVALID;
  }
  tlb_clock = 0;
}

/* Remove the page that holds va from the TLB if it is there, a
 * page of PAGE_SIZE bytes or (part 3) a huge page, and leave every other
 * entry as it is; x86 has the instruction invlpg for this. Software calls
 * it after it changed an entry that had PTE_P, since the TLB may still
 * hold the translation of the old entry. */
void mmu_tlb_invalidate(uint64_t va) {
  tlb_entry *e = tlb_lookup(va);
  if (e) {
    e->t = INVALID;
  }
}

/* Translate va for an access of kind acc (MEM_FETCH, MEM_READ or
 * MEM_WRITE). Returns 0 and sets *pa, or -1 on a page fault.
 *
 * The result. The page tables from mmu_cr3() map va when every entry on
 * its way has PTE_P, down to the entry of level 0, which maps a page of
 * PAGE_SIZE bytes, or (part 3) to an entry of level 1 with PTE_PS, which
 * maps a huge page. *pa is then the physical address held in that entry
 * plus the offset of va in its page (the layouts above). A va that is not
 * mapped is a page fault, and so is a MEM_WRITE to a page whose entry has
 * no PTE_W, whether the TLB or the tables gave the entry. PTE_U is not
 * checked. Every page fault adds one to page_faults.
 *
 * The TLB. Every call looks va up in the TLB once and counts the lookup
 * in tlb_hits or in tlb_misses. A hit gives the translation without
 * reading the tables. A miss walks the tables in guest memory from
 * mmu_cr3(), reading the entries through the cache with pte_read, and a
 * walk that finds the page leaves it in the TLB with the flags of its
 * entry as they are after the walk. The TLB holds at most one entry for
 * a page, and one entry holds one page of either size: a huge page takes
 * one entry for all of its 512 pages of PAGE_SIZE bytes. The size of the
 * TLB and its replacement are yours to choose, with one requirement: a
 * page that was just translated is found in the TLB by the next lookup of
 * any address in it, and stays there until mmu_tlb_flush,
 * mmu_tlb_invalidate of an address in it, or until other pages push it
 * out.
 *
 * PTE_A and PTE_D. After a walk the entry that maps the page has PTE_A,
 * and PTE_D as well after a MEM_WRITE that the entry permits, one with
 * PTE_W in the entry. A MEM_WRITE that is a page fault leaves PTE_D as
 * it was, as x86 normally does. An entry that already has the bits the
 * walk sets is not written. A hit changes no entry. PTE_D is exact, as
 * on x86: a page that was written has PTE_D in its entry, even if it
 * entered the TLB on a read. A MEM_WRITE that finds its page in the TLB
 * with PTE_W but without PTE_D therefore counts as a miss and walks, so
 * that the entry and the TLB get PTE_D. The operating system reads PTE_D
 * to know whether a page was written since it was mapped. */
int mmu_translate(uint64_t va, int acc, uint64_t *pa) {
  tlb_clock++;
  tlb_entry *e = tlb_lookup(va);
  int special_miss =
      e && acc == MEM_WRITE && e->pte & PTE_W && !(e->pte & PTE_D);

  if (e && !special_miss) {
    tlb_hits++;
    if (!(e->pte & PTE_W) && acc == MEM_WRITE) {
      page_faults++;
      return -1;
    }
    uint64_t size = e->t == HUGE_PAGE ? HUGE_PAGE_SIZE : PAGE_SIZE;
    *pa = pte_addr(e->pte) | (va & (size - 1));
    return 0;
  }

  tlb_misses++;
  uint64_t pa_entry;
  int is_huge_page;
  int s = pagetable_lookup(va, acc, &pa_entry, &is_huge_page);
  if (s == -1) {
    page_faults++;
    return -1;
  }
  if (acc == MEM_WRITE && !(pa_entry & PTE_W)) {
    page_faults++;
    tlb_fill(va, pa_entry, is_huge_page);
    return -1;
  }

  if (e) { // Special miss, update current tlb_entry
    e->pte = pa_entry;
  } else { // Normal, update tlb
    tlb_fill(va, pa_entry, is_huge_page);
  }
  uint64_t size = is_huge_page ? HUGE_PAGE_SIZE : PAGE_SIZE;
  *pa = pte_addr(pa_entry) | (va & (size - 1));
  return 0;
}
