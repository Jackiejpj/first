#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "riscv.h"
#include "defs.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"
/*
 * the kernel's page table.
 */
pagetable_t kernel_pagetable;

extern char etext[];  // kernel.ld sets this to end of kernel code.

extern char trampoline[]; // trampoline.S

// Make a direct-map page table for the kernel.
pagetable_t
kvmmake(void)
{
  pagetable_t kpgtbl;

  kpgtbl = (pagetable_t) kalloc();
  memset(kpgtbl, 0, PGSIZE);

  // uart registers
  kvmmap(kpgtbl, UART0, UART0, PGSIZE, PTE_R | PTE_W);

  // virtio mmio disk interface
  kvmmap(kpgtbl, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);

#ifdef LAB_NET
  // PCI-E ECAM (configuration space), for pci.c
  kvmmap(kpgtbl, 0x30000000L, 0x30000000L, 0x10000000, PTE_R | PTE_W);

  // pci.c maps the e1000's registers here.
  kvmmap(kpgtbl, 0x40000000L, 0x40000000L, 0x20000, PTE_R | PTE_W);
#endif  

  // PLIC
  kvmmap(kpgtbl, PLIC, PLIC, 0x4000000, PTE_R | PTE_W);

  // map kernel text executable and read-only.
  kvmmap(kpgtbl, KERNBASE, KERNBASE, (uint64)etext-KERNBASE, PTE_R | PTE_X);

  // map kernel data and the physical RAM we'll make use of.
  kvmmap(kpgtbl, (uint64)etext, (uint64)etext, PHYSTOP-(uint64)etext, PTE_R | PTE_W);

  // map the trampoline for trap entry/exit to
  // the highest virtual address in the kernel.
  kvmmap(kpgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

  // allocate and map a kernel stack for each process.
  proc_mapstacks(kpgtbl);
  
  return kpgtbl;
}

// Initialize the kernel_pagetable, shared by all CPUs.
void
kvminit(void)
{
  kernel_pagetable = kvmmake();
}

// Switch the current CPU's h/w page table register to
// the kernel's page table, and enable paging.
void
kvminithart()
{
  // wait for any previous writes to the page table memory to finish.
  sfence_vma();

  w_satp(MAKE_SATP(kernel_pagetable));

  // flush stale entries from the TLB.
  sfence_vma();
}

// Return the address of the PTE in page table pagetable
// that corresponds to virtual address va.  If alloc!=0,
// create any required page-table pages.
//
// The risc-v Sv39 scheme has three levels of page-table
// pages. A page-table page contains 512 64-bit PTEs.
// A 64-bit virtual address is split into five fields:
//   39..63 -- must be zero.
//   30..38 -- 9 bits of level-2 index.
//   21..29 -- 9 bits of level-1 index.
//   12..20 -- 9 bits of level-0 index.
//    0..11 -- 12 bits of byte offset within the page.
// Walk down to target_level, or stop early if an existing leaf is found.
// If levelp is non-null, report the actual level of the returned PTE.
static pte_t *
walklevel(pagetable_t pagetable, uint64 va, int alloc,
          int target_level, int *levelp)
{
  if(va >= MAXVA)
    panic("walk");
  if(target_level < 0 || target_level > 2)
    panic("walklevel");

  for(int level = 2; level > target_level; level--){
    pte_t *pte = &pagetable[PX(level, va)];

    if(*pte & PTE_V){
      if(PTE_LEAF(*pte)){
        if(levelp)
          *levelp = level;
        return pte;
      }
      pagetable = (pagetable_t)PTE2PA(*pte);
    } else {
      pagetable_t child;

      if(!alloc || (child = (pagetable_t)kalloc()) == 0)
        return 0;
      memset(child, 0, PGSIZE);
      *pte = PA2PTE(child) | PTE_V;
      pagetable = child;
    }
  }

  if(levelp)
    *levelp = target_level;
  return &pagetable[PX(target_level, va)];
}

pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  return walklevel(pagetable, va, alloc, 0, 0);
}

// Look up a virtual address, return the physical address,
// or 0 if not mapped.
// Can only be used to look up user pages.

uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;
  int level;

  if(va >= MAXVA)
    return 0;

  pte = walklevel(pagetable, va, 0, 0, &level);
  if(pte == 0)
    return 0;
  if((*pte & PTE_V) == 0)
    return 0;
  if((*pte & PTE_U) == 0)
    return 0;
  if(!PTE_LEAF(*pte))
    return 0;

  pa = PTE2PA(*pte);
  if(level == 1){
    // Keep walkaddr's usual contract: return the base of the
    // containing 4KB physical page, not the exact byte address.
    pa += PGROUNDDOWN(va) & (SUPERPGSIZE - 1);
  } else if(level != 0){
    return 0;
  }

  return pa;
}
#if defined(LAB_PGTBL) || defined(SOL_MMAP) || defined(SOL_COW)

static void
vmprintwalk(pagetable_t pagetable, int level, uint64 va_prefix){
  static char *indent[]={
    "",
    " ..",
    " .. ..",
    " .. .. ..",
  };

  for(int i = 0;i < 512;i++){
    pte_t pte = pagetable[i];
    if((pte & PTE_V)==0){
      continue;
    }
    uint64 va = va_prefix | ((uint64)i << PXSHIFT(level));
    int leaf = (level == 0) || PTE_LEAF(pte);

    if(leaf){
      char perm[5];
      perm[0] = (pte & PTE_R) ? 'r' : '-';
      perm[1] = (pte & PTE_W) ? 'w' : '-';
      perm[2] = (pte & PTE_X) ? 'x' : '-';
      perm[3] = (pte & PTE_U) ? 'u' : '-';
      perm[4] = 0;

      printf("%s%p: pte %p pa %p perm %s%s\n",
       indent[3 - level],
       (void *)va,
       (void *)pte,
       (void *)PTE2PA(pte),
       perm,
       level == 1 ? " superpage" : "");
    } else {
      printf("%s%p: pte %p pa %p\n",
             indent[3 - level],
             (void *)va,
             (void *)pte,
             (void *)PTE2PA(pte));

      vmprintwalk((pagetable_t)PTE2PA(pte), level - 1, va);
    }
  }
}
void
vmprint(pagetable_t pagetable) {
  printf("page table %p\n", pagetable);
  vmprintwalk(pagetable, 2, 0);
}
#endif


// Create mappings used only by the kernel page table.
// Use a level-1 leaf for each aligned 2MB region; use ordinary
// level-0 leaves for the unaligned prefix/suffix and small mappings.
static int
kvmmappages(pagetable_t pagetable, uint64 va, uint64 size,
            uint64 pa, int perm)
{
  uint64 a, last, step;
  pte_t *pte;
  pagetable_t level1;

  if((va % PGSIZE) != 0)
    panic("kvmmappages: va not aligned");
  if((pa % PGSIZE) != 0)
    panic("kvmmappages: pa not aligned");
  if((size % PGSIZE) != 0)
    panic("kvmmappages: size not aligned");
  if(size == 0)
    panic("kvmmappages: size");
  if(va >= MAXVA || size > MAXVA - va)
    panic("kvmmappages: va range");

  a = va;
  last = va + size;  // exclusive end

  while(a < last){
    if(XV6_SUPERPAGES && (a % SUPERPGSIZE) == 0 &&
       (pa % SUPERPGSIZE) == 0 &&
       last - a >= SUPERPGSIZE){
      // pagetable is level 2. Ensure its entry points to a level-1 table.
      pte = &pagetable[PX(2, a)];
      if(*pte & PTE_V){
        // A valid PTE with any R/W/X bit is already a leaf, not a table.
        if(*pte & (PTE_R | PTE_W | PTE_X))
          panic("kvmmappages: level-2 leaf");
        level1 = (pagetable_t)PTE2PA(*pte);
      } else {
        level1 = (pagetable_t)kalloc();
        if(level1 == 0)
          return -1;
        memset(level1, 0, PGSIZE);
        *pte = PA2PTE(level1) | PTE_V;
      }

      // Install a leaf directly in level 1. pa is 2MB-aligned here.
      pte = &level1[PX(1, a)];
      step = SUPERPGSIZE;
    } else {
      // Ordinary 4KB mapping. walk() allocates down to level 0.
      pte = walk(pagetable, a, 1);
      if(pte == 0)
        return -1;
      step = PGSIZE;
    }
    if(*pte & PTE_V)
      panic("kvmmappages: remap");

    *pte = PA2PTE(pa) | perm | PTE_V;
    a += step;
    pa += step;
  }

  return 0;
}
// add a mapping to the kernel page table.
// only used when booting.
// does not flush TLB or enable paging.
void
kvmmap(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  if(kvmmappages(kpgtbl, va, sz, pa, perm) != 0)
    panic("kvmmap");
}

// Return 1 if no entry of this page-table page is valid, so that the page
// can be freed (or replaced by a superpage leaf).
static int
pagetable_empty(pagetable_t pagetable)
{
  for(int i = 0; i < 512; i++)
    if(pagetable[i] & PTE_V)
      return 0;
  return 1;
}

// Create PTEs for virtual addresses starting at va that refer to
// physical addresses starting at pa.
// va and size MUST be page-aligned.
// Uses 2 MiB leaves where va, pa and the remaining size allow it (and
// superpages are configured), 4 KiB leaves otherwise.
// Returns 0 on success, -1 if walk() couldn't
// allocate a needed page-table page.
int
mappages(pagetable_t pagetable, uint64 va, uint64 size,
         uint64 pa, int perm)
{
  uint64 a, end, step;

  if((va % PGSIZE) != 0)
    panic("mappages: va not aligned");
  if((pa % PGSIZE) != 0)
    panic("mappages: pa not aligned");
  if((size % PGSIZE) != 0)
    panic("mappages: size not aligned");
  if(size == 0)
    panic("mappages: size");
  if(va >= MAXVA || size > MAXVA - va)
    panic("mappages: range");

  a = va;
  end = va + size;

  while(a < end){
    // A 2 MiB leaf is used only when superpages are configured on and
    // both addresses and the remaining length allow it.
    int use_super = XV6_SUPERPAGES &&
      (a % SUPERPGSIZE) == 0 &&
      (pa % SUPERPGSIZE) == 0 &&
      end - a >= SUPERPGSIZE;
    int level;
    pte_t *pte;

    step = use_super ? SUPERPGSIZE : PGSIZE;
    pte = walklevel(pagetable, a, 1, use_super ? 1 : 0, &level);
    if(pte == 0)
      return -1;

    if(*pte & PTE_V){
      // A previous demotion may have left an empty L0 page table.
      if(use_super && level == 1 && !PTE_LEAF(*pte)){
        pagetable_t level0 = (pagetable_t)PTE2PA(*pte);
        if(!pagetable_empty(level0))
          panic("mappages: nonempty table");
        kfree((void *)level0);
        *pte = 0;
      } else {
        panic("mappages: remap");
      }
    }

    if(use_super && level != 1)
      panic("mappages: bad super level");
    if(!use_super && level != 0)
      panic("mappages: bad page level");

    *pte = PA2PTE(pa) | perm | PTE_V;
    a += step;
    pa += step;
  }

  return 0;
}

// create an empty user page table.
// returns 0 if out of memory.
pagetable_t
uvmcreate()
{
  pagetable_t pagetable;
  pagetable = (pagetable_t) kalloc();
  if(pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);
  return pagetable;
}

// Replace one L1 superpage leaf with 512 L0 leaves that refer to the
// same physical memory. This is a one-way demotion: the constituent
// pages will subsequently return to kmem through kfree().
static int
demote_superpage(pagetable_t pagetable, uint64 va)
{
  int level;
  pte_t *pte = walklevel(pagetable, va, 0, 0, &level);

  if(pte == 0 || (*pte & PTE_V) == 0 ||
     !PTE_LEAF(*pte) || level != 1)
    return -1;

  pagetable_t level0 = (pagetable_t)kalloc();
  if(level0 == 0)
    return -1;
  memset(level0, 0, PGSIZE);

  uint64 pa = PTE2PA(*pte);
  uint flags = PTE_FLAGS(*pte);

  for(int i = 0; i < 512; i++)
    level0[i] = PA2PTE(pa + (uint64)i * PGSIZE) | flags;

  // Publish the complete L0 table only after all entries are ready.
  *pte = PA2PTE(level0) | PTE_V;
  sfence_vma();
  return 0;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. It's OK if the mappings don't exist.
// Optionally free the physical memory (dropping one reference each).
// A superpage fully inside the range is removed as a whole; one that is
// only partly covered is first demoted to 4 KiB leaves.
void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a, end;

  if((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");
  if(va >= MAXVA || npages > (MAXVA - va) / PGSIZE)
    panic("uvmunmap: range");

  end = va + npages * PGSIZE;
  a = va;

  while(a < end){
    int level;
    pte_t *pte = walklevel(pagetable, a, 0, 0, &level);

    // Preserve the current local behavior for sparse/lazy mappings.
    if(pte == 0 || (*pte & PTE_V) == 0){
      a += PGSIZE;
      continue;
    }
    if(!PTE_LEAF(*pte))
      panic("uvmunmap: not a leaf");

    if(level == 1){
      uint64 superbase = a & ~(SUPERPGSIZE - 1);

      if(a == superbase && end - a >= SUPERPGSIZE){
        uint64 pa = PTE2PA(*pte);
        *pte = 0;
        sfence_vma();
        if(do_free)
          superfree((void *)pa);
        a += SUPERPGSIZE;
        continue;
      }

      // The unmap range covers only part of this superpage.
      if(demote_superpage(pagetable, a) < 0)
        panic("uvmunmap: demote");

      // Do not advance: walk the same VA again, now as an L0 leaf.
      continue;
    }

    if(level != 0)
      panic("uvmunmap: bad level");

    uint64 pa = PTE2PA(*pte);
    *pte = 0;
    sfence_vma();
    if(do_free)
      kfree((void *)pa);
    a += PGSIZE;
  }
}

// Allocate PTEs and physical memory to grow process from oldsz to
// newsz, which need not be page aligned.  Returns new size or 0 on error.
// flags: UVM_SUPER lets 2 MiB-aligned ranges use the superpage pool;
// UVM_NOZERO skips zero-filling (only used by sbrk in ATTACK=1 builds).
uint64
uvmallocmode(pagetable_t pagetable, uint64 oldsz, uint64 newsz, int xperm, int flags)
{
  int allow_super = (flags & UVM_SUPER) != 0;
  char *mem;
  uint64 a, step;

  if(newsz < oldsz)
    return oldsz;
  if(newsz > MMAPBASE)
    return 0;

  oldsz = PGROUNDUP(oldsz);
  for(a = oldsz; a < newsz; a += step){
    int is_super =
      allow_super && (a % SUPERPGSIZE) == 0 &&
      newsz - a >= SUPERPGSIZE;

    step = is_super ? SUPERPGSIZE : PGSIZE;
    mem = is_super ? (char *)superalloc() : (char *)kalloc();

    // Falling back preserves sbrk() functionality if the dedicated
    // superpage pool is temporarily exhausted.
    if(mem == 0 && is_super){
      is_super = 0;
      step = PGSIZE;
      mem = (char *)kalloc();
    }

    if(mem == 0){
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }

    if((flags & UVM_NOZERO) == 0)
      memset(mem, 0, step);
    if(mappages(pagetable, a, step, (uint64)mem,
                PTE_R | PTE_U | xperm) != 0){
      if(is_super)
        superfree(mem);
      else
        kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
  }

  return newsz;
}

uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz, int xperm)
{
  return uvmallocmode(pagetable, oldsz, newsz, xperm, UVM_SUPER);
}

// Deallocate user pages to bring the process size from oldsz to
// newsz.  oldsz and newsz need not be page-aligned, nor does newsz
// need to be less than oldsz.  oldsz can be larger than the actual
// process size.  Returns the new process size.
uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if(newsz >= oldsz)
    return oldsz;

  if(PGROUNDUP(newsz) < PGROUNDUP(oldsz)){
    uint64 first = PGROUNDUP(newsz);
    int level;
    pte_t *pte = walklevel(pagetable, first, 0, 0, &level);
    if(pte && (*pte & PTE_V) && level == 1 && first % SUPERPGSIZE &&
       demote_superpage(pagetable, first) < 0)
      return oldsz;
    int npages = (PGROUNDUP(oldsz) - first) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;
}

// Recursively free page-table pages.
// All leaf mappings must already have been removed.
void
freewalk(pagetable_t pagetable)
{
  // there are 2^9 = 512 PTEs in a page table.
  for(int i = 0; i < 512; i++){
    pte_t pte = pagetable[i];
    if((pte & PTE_V) && (pte & (PTE_R|PTE_W|PTE_X)) == 0){
      // this PTE points to a lower-level page table.
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pagetable[i] = 0;
    } else if(pte & PTE_V){
      // backtrace();
      panic("freewalk: leaf");
    }
  }
  kfree((void*)pagetable);
}

// Free user memory pages,
// then free page-table pages.
void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if(sz > 0)
    uvmunmap(pagetable, 0, PGROUNDUP(sz)/PGSIZE, 1);
  freewalk(pagetable);
}

// Share leaves across fork. Only previously writable user pages become COW.
int
uvmcopy(pagetable_t old, pagetable_t new, uint64 sz)
{
  uint64 i = 0;
  while(i < sz){
    int level;
    pte_t *pte = walklevel(old, i, 0, 0, &level);
    if(pte == 0 || (*pte & PTE_V) == 0){
      i += PGSIZE;
      continue;
    }
    if(!PTE_LEAF(*pte) || level > 1)
      panic("uvmcopy: bad leaf");
    uint64 step = level == 1 ? SUPERPGSIZE : PGSIZE;
    uint64 pa = PTE2PA(*pte);
    uint flags = PTE_FLAGS(*pte);
    if((flags & (PTE_W | PTE_U)) == (PTE_W | PTE_U))
      flags = (flags & ~PTE_W) | PTE_COW;
    if(mappages(new, i, step, pa, flags) < 0)
      goto err;
    if(level == 1)
      superaddref(pa);
    else
      kaddref(pa);
    *pte = PA2PTE(pa) | flags;
    i += step;
  }
  sfence_vma();
  return 0;

err:
  uvmunmap(new, 0, i / PGSIZE, 1);
  sfence_vma();
  return -1;
}

// Inherit parent p's VMAs into child np during fork().
//  - Already-mapped MAP_PRIVATE pages are shared read-only with PTE_COW
//    and kaddref(), so the first write by either parent or child triggers
//    cowresolve() to allocate a private physical page and copy the data.
//  - Already-mapped MAP_SHARED pages are shared directly with kaddref()
//    (never marked COW) so both processes see each other's updates.
//  - Unfaulted pages remain unmapped (lazy allocation preserved).
//
// Lock discipline: kfork() holds np->lock, so this function must NEVER
// sleep (no fileclose() on error). We map all PTEs first and only call
// filedup() once everything has succeeded.
int
vma_fork(struct proc *p, struct proc *np)
{
  for(int i = 0; i < NVMA; i++){
    struct vma *v = &p->vmas[i];
    if(!v->used)
      continue;

    // Mark np->vmas[i] before mapping so the err: path also cleans up any
    // pages already mapped for this VMA if mappages() fails halfway.
    np->vmas[i] = *v;
    np->vmas[i].f = 0;  // populated only after all mappings succeed

    uint64 vstart = v->addr;
    uint64 vend = vstart + PGROUNDUP(v->length);

    for(uint64 va = vstart; va < vend; va += PGSIZE){
      pte_t *pte = walk(p->pagetable, va, 0);
      if(pte == 0 || (*pte & PTE_V) == 0)
        continue;

      uint64 pa = PTE2PA(*pte);
      uint flags = PTE_FLAGS(*pte);

      if(v->flags == MAP_PRIVATE){
        // Turn writable private pages into COW in both parent and child.
        if((flags & (PTE_W | PTE_U)) == (PTE_W | PTE_U)){
          flags = (flags & ~PTE_W) | PTE_COW;
          *pte = PA2PTE(pa) | flags;
        }
        if(mappages(np->pagetable, va, PGSIZE, pa, flags) < 0)
          goto err;
      } else {
        // MAP_SHARED: share the same physical page directly without COW.
        // Clear child's PTE_D so child only writes back if child writes it.
        if(mappages(np->pagetable, va, PGSIZE, pa, flags & ~PTE_D) < 0)
          goto err;
      }
      kaddref(pa);
    }
  }

  // All page-table mappings succeeded; now bump file refcounts (cannot fail).
  for(int i = 0; i < NVMA; i++){
    if(np->vmas[i].used)
      np->vmas[i].f = filedup(p->vmas[i].f);
  }
  sfence_vma();
  return 0;

err:
  // Roll back every VMA PTE already mapped into np (no sleeping calls).
  for(int i = 0; i < NVMA; i++){
    if(np->vmas[i].used){
      uvmunmap(np->pagetable, np->vmas[i].addr,
               PGROUNDUP(np->vmas[i].length) / PGSIZE, 1);
      np->vmas[i].used = 0;
    }
  }
  sfence_vma();
  return -1;
}

// Make one COW leaf writable. If a 2MB copy cannot be allocated, split
// the current mapping and copy only the affected 4KB constituent.
static uint64
cowresolve(pagetable_t pagetable, uint64 va)
{
  int level;
  va = PGROUNDDOWN(va);
  pte_t *pte = walklevel(pagetable, va, 0, 0, &level);
  uint required = PTE_V | PTE_U | PTE_COW;
  if(pte == 0 || (*pte & required) != required || level > 1)
    return 0;

  uint64 pa = PTE2PA(*pte);
  uint flags = (PTE_FLAGS(*pte) | PTE_W) & ~PTE_COW;
  if(level == 1){
    if(superexclusive(pa)){
      *pte = PA2PTE(pa) | flags;
      sfence_vma();
      return walkaddr(pagetable, va);
    }
    char *mem = superalloc();
    if(mem){
      memmove(mem, (void *)pa, SUPERPGSIZE);
      *pte = PA2PTE((uint64)mem) | flags;
      sfence_vma();
      superfree((void *)pa);
      return walkaddr(pagetable, va);
    }
    if(demote_superpage(pagetable, va) < 0)
      return 0;
    return cowresolve(pagetable, va);
  }

  if(krefcnt(pa) == 1){
    *pte = PA2PTE(pa) | flags;
    sfence_vma();
    return pa;
  }
  char *mem = kalloc();
  if(mem == 0)
    return 0;
  memmove(mem, (void *)pa, PGSIZE);
  *pte = PA2PTE((uint64)mem) | flags;
  sfence_vma();
  kfree((void *)pa);
  return (uint64)mem;
}
// mark a PTE invalid for user access.
// used by exec for the user stack guard page.
void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  
  pte = walk(pagetable, va, 0);
  if(pte == 0)
    panic("uvmclear");
  *pte &= ~PTE_U;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int
copyout(pagetable_t pagetable, uint64 dstva, char *src, uint64 len)
{
  uint64 n, va0, pa0;
  pte_t *pte;

  while(len > 0){
    va0 = PGROUNDDOWN(dstva);
    if (va0 >= MAXVA)
      return -1;

    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0) {
      if((pa0 = vmfault(pagetable, va0, 0)) == 0) {
        return -1;
      }
    }

    if((pte = walk(pagetable, va0, 0)) == 0) {
      // printf("copyout: pte should exist %lx %ld\n", dstva, len);
      return -1;
    }


    if(*pte & PTE_COW){
      if((pa0 = cowresolve(pagetable, va0)) == 0)
        return -1;
      pte = walk(pagetable, va0, 0);
    }
    // forbid copyout over read-only user text pages.
    if((*pte & PTE_W) == 0)
      return -1;
    *pte |= PTE_A | PTE_D;
    
    n = PGSIZE - (dstva - va0);
    if(n > len)
      n = len;
    memmove((void *)(pa0 + (dstva - va0)), src, n);

    len -= n;
    src += n;
    dstva = va0 + PGSIZE;
  }
  return 0;
}

// Copy from user to kernel.
// Copy len bytes to dst from virtual address srcva in a given page table.
// Return 0 on success, -1 on error.
int
copyin(pagetable_t pagetable, char *dst, uint64 srcva, uint64 len)
{
  uint64 n, va0, pa0;
  
  while(len > 0){
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0) {
      if((pa0 = vmfault(pagetable, va0, 1)) == 0) {
        return -1;
      }
    }
    n = PGSIZE - (srcva - va0);
    if(n > len)
      n = len;
    memmove(dst, (void *)(pa0 + (srcva - va0)), n);

    len -= n;
    dst += n;
    srcva = va0 + PGSIZE;
  }
  return 0;
}

// Copy a null-terminated string from user to kernel.
// Copy bytes to dst from virtual address srcva in a given page table,
// until a '\0', or max.
// Return 0 on success, -1 on error.
int
copyinstr(pagetable_t pagetable, char *dst, uint64 srcva, uint64 max)
{
  uint64 n, va0, pa0;
  int got_null = 0;

  while(got_null == 0 && max > 0){
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;
    n = PGSIZE - (srcva - va0);
    if(n > max)
      n = max;

    char *p = (char *) (pa0 + (srcva - va0));
    while(n > 0){
      if(*p == '\0'){
        *dst = '\0';
        got_null = 1;
        break;
      } else {
        *dst = *p;
      }
      --n;
      --max;
      p++;
      dst++;
    }

    srcva = va0 + PGSIZE;
  }
  if(got_null){
    return 0;
  } else {
    return -1;
  }
}


// Return the active VMA covering virtual address va, or 0 if none.
static struct vma *
find_vma(struct proc *p, uint64 va)
{
  for(int i = 0; i < NVMA; i++){
    struct vma *v = &p->vmas[i];
    if(v->used && va >= v->addr && va < v->addr + PGROUNDUP(v->length))
      return v;
  }
  return 0;
}

// Handle a page fault at page-aligned va belonging to VMA v.
// Supports both lazy loading from the backing file and COW resolution on
// shared MAP_PRIVATE pages after fork().
static uint64
vma_fault(pagetable_t pagetable, struct vma *v, uint64 va, int read)
{
  // Permission check against VMA's prot before touching memory or disk.
  if(read && (v->prot & PROT_READ) == 0)
    return 0;
  if(!read && (v->prot & PROT_WRITE) == 0)
    return 0;

  pte_t *pte = walk(pagetable, va, 0);
  if(pte && (*pte & PTE_V)){
    // Page is already mapped: only a write to a COW page is recoverable.
    if(!read && (*pte & PTE_COW))
      return cowresolve(pagetable, va);
    return 0;
  }

  // Lazy allocation: allocate one 4 KiB page, zero-fill (for partial tail
  // past EOF), read file data, and map with VMA permissions.
  uint64 mem = (uint64)kalloc();
  if(mem == 0)
    return 0;
  memset((void *)mem, 0, PGSIZE);

  uint64 file_off = v->offset + (va - v->addr);
  ilock(v->f->ip);
  int r = readi(v->f->ip, 0, mem, file_off, PGSIZE);
  iunlock(v->f->ip);
  if(r < 0){
    kfree((void *)mem);
    return 0;
  }

  int perm = PTE_U;
  if(v->prot & PROT_READ)
    perm |= PTE_R;
  if(v->prot & PROT_EXEC)
    perm |= PTE_X;
  if(v->prot & PROT_WRITE)
    // RISC-V Sv39 forbids (R=0, W=1) leaf PTEs, so writable always includes R.
    perm |= PTE_W | PTE_R;

  if(mappages(pagetable, va, PGSIZE, mem, perm) != 0){
    kfree((void *)mem);
    return 0;
  }
  return mem;
}

// Handle a user page fault (from usertrap, or from copyin/copyout):
//  - a write to a PTE_COW page gets a private copy (cowresolve), or the
//    page is simply made writable again if this was its last reference;
//  - a touch of a page that sys_sbrk() reserved lazily gets a fresh,
//    zeroed page.
// Returns 0 if va is invalid, an unrecoverable fault, or out of physical
// memory (the caller then kills the process), else the physical address.
uint64
vmfault(pagetable_t pagetable, uint64 va, int read)
{
  uint64 mem;
  struct proc *p = myproc();

  if(p == 0 || va >= USYSCALL)
    return 0;
  va = PGROUNDDOWN(va);

  // Path 1: normal user address space [0, p->sz) (COW or lazy sbrk).
  if(va < p->sz){
    pte_t *pte = walk(pagetable, va, 0);
    if(pte && (*pte & PTE_V)){
      if(!read && (*pte & PTE_COW))
        return cowresolve(pagetable, va);
      return 0;
    }
    if(pagetable != p->pagetable)
      return 0;
    mem = (uint64) kalloc();
    if(mem == 0)
      return 0;
    memset((void *) mem, 0, PGSIZE);
    if(mappages(p->pagetable, va, PGSIZE, mem, PTE_W|PTE_U|PTE_R) != 0){
      kfree((void *)mem);
      return 0;
    }
    return mem;
  }

  // Path 2: memory-mapped file region (VMA).
  if(pagetable != p->pagetable)
    return 0;
  struct vma *v = find_vma(p, va);
  if(v == 0)
    return 0;
  return vma_fault(pagetable, v, va, read);
}

int
ismapped(pagetable_t pagetable, uint64 va) {
  pte_t *pte = walk(pagetable, va, 0);
  if (pte == 0) {
    return 0;
  }
  if (*pte & PTE_V){
    return 1;
  }
  return 0;
}



#ifdef LAB_PGTBL
pte_t*
pgpte(pagetable_t pagetable, uint64 va) {
  return walk(pagetable, va, 0);
}
#endif
