// Physical memory allocator (lock lab "Memory allocator" + COW + superpages).
//
// Layout of RAM above the kernel image:
//
//   end ........ SUPERBASE    4 KiB pages, per-CPU free lists (kalloc/kfree)
//   SUPERBASE .. PHYSTOP      NSUPER reserved 2 MiB extents (superalloc)
//
// Per-CPU lists: kmem[cpu][0] is the "hot" list a CPU allocates from;
// kmem[cpu][1] holds overflow once a CPU keeps more than KEEP_PAGES free
// pages. A CPU whose lists are empty steals a batch of STEAL_BATCH pages
// from other CPUs (take), so allocation normally touches only the local,
// uncontended lock.
//
// refs[] holds one reference count per 4 KiB physical page, shared by
// both pools. COW fork raises it (kaddref); kfree only recycles a page when
// its count drops to zero. A superpage holds one reference on each of its
// 512 constituent pages, so it can be split (demoted) into 4 KiB mappings
// without changing ownership; the extent returns to the superpage pool
// once all 512 constituents are free again (supermem.live[] counts them).

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void*, void*);
extern char end[];

#ifndef XV6_SUPERPAGES
#define XV6_SUPERPAGES 1
#endif
#ifndef XV6_SUPERPAGE_COUNT
#define XV6_SUPERPAGE_COUNT 16
#endif
#if XV6_SUPERPAGES && (XV6_SUPERPAGE_COUNT < 1 || XV6_SUPERPAGE_COUNT > 32)
#error "SUPERPAGE_COUNT must be between 1 and 32"
#endif
#define NSUPER (XV6_SUPERPAGES ? XV6_SUPERPAGE_COUNT : 0)
#define SUPERBASE (PHYSTOP - (uint64)NSUPER * SUPERPGSIZE)
#define SUPERPAGES_4K (SUPERPGSIZE / PGSIZE)

// Atomic references keep the per-CPU free lists independent. The pool
// counts live constituent pages so a demoted extent can be recycled.
static int refs[(PHYSTOP - KERNBASE) / PGSIZE];

struct run { struct run *next; };
struct {
  struct spinlock lock;
  struct run *freelist;
  int nfree;
} __attribute__((aligned(64))) kmem[NCPU][2];

#define STEAL_BATCH 64
#define KEEP_PAGES 32

static struct {
  struct spinlock lock;
  struct run *freelist;
  int live[XV6_SUPERPAGE_COUNT ? XV6_SUPERPAGE_COUNT : 1];
} supermem;

// Index of the 4 KiB physical page pa in refs[].
static int
pageindex(uint64 pa)
{
  if(pa % PGSIZE || pa < PGROUNDUP((uint64)end) || pa >= PHYSTOP)
    panic("pageindex");
  return (pa - KERNBASE) / PGSIZE;
}

// Add a reference to an allocated page (a new COW sharer).
void
kaddref(uint64 pa)
{
  if(__atomic_fetch_add(&refs[pageindex(pa)], 1, __ATOMIC_RELAXED) < 1)
    panic("kaddref");
}

// Current number of references; 1 means the caller is the only owner.
int
krefcnt(uint64 pa)
{
  return __atomic_load_n(&refs[pageindex(pa)], __ATOMIC_ACQUIRE);
}

// Drop one or all constituent references of a reserved extent.
static void
superput(uint64 pa, int pages)
{
  int extent = (pa - SUPERBASE) / SUPERPGSIZE;
  int first = pageindex(pa);
  acquire(&supermem.lock);
  for(int i = 0; i < pages; i++){
    int old = __atomic_fetch_sub(&refs[first + i], 1, __ATOMIC_ACQ_REL);
    if(old < 1)
      panic("superput: refcount");
    if(old == 1)
      supermem.live[extent]--;
  }
  if(supermem.live[extent] == 0){
    struct run *r = (struct run *)(SUPERBASE + (uint64)extent * SUPERPGSIZE);
    r->next = supermem.freelist;
    supermem.freelist = r;
  }
  release(&supermem.lock);
}

// Allocate one 2 MiB extent from the reserved pool, or 0 if none is free.
// The contents are not cleared; callers zero or overwrite them.
void *
superalloc(void)
{
  acquire(&supermem.lock);
  struct run *r = supermem.freelist;
  if(r){
    supermem.freelist = r->next;
    uint64 pa = (uint64)r;
    int first = pageindex(pa);
    for(int i = 0; i < SUPERPAGES_4K; i++)
      __atomic_store_n(&refs[first + i], 1, __ATOMIC_RELAXED);
    supermem.live[(pa - SUPERBASE) / SUPERPGSIZE] = SUPERPAGES_4K;
  }
  release(&supermem.lock);
  return r;
}

// Drop the references held by one whole superpage mapping.
void
superfree(void *pa)
{
  uint64 addr = (uint64)pa;
  if(addr < SUPERBASE || addr >= PHYSTOP || addr % SUPERPGSIZE)
    panic("superfree");
  superput(addr, SUPERPAGES_4K);
}

// A COW fork shares a whole superpage: reference every constituent.
void
superaddref(uint64 pa)
{
  for(int i = 0; i < SUPERPAGES_4K; i++)
    kaddref(pa + i * PGSIZE);
}

// 1 if no other mapping shares any part of this superpage, so a COW
// write fault may simply make it writable again.
int
superexclusive(uint64 pa)
{
  for(int i = 0; i < SUPERPAGES_4K; i++)
    if(krefcnt(pa + i * PGSIZE) != 1)
      return 0;
  return 1;
}

// Push a free page onto CPU id's list of the given tier.
static void
put(int id, int tier, struct run *r)
{
  acquire(&kmem[id][tier].lock);
  r->next = kmem[id][tier].freelist;
  kmem[id][tier].freelist = r;
  __atomic_fetch_add(&kmem[id][tier].nfree, 1, __ATOMIC_RELAXED);
  release(&kmem[id][tier].lock);
}

// Steal up to limit pages from donor's list: return one to the caller and
// move the rest onto CPU id's hot list. Only one lock is held at a time,
// so concurrent steals between CPUs cannot deadlock.
static struct run *
take(int donor, int tier, int id, int limit)
{
  if(__atomic_load_n(&kmem[donor][tier].nfree, __ATOMIC_RELAXED) == 0)
    return 0;
  acquire(&kmem[donor][tier].lock);
  int n = __atomic_load_n(&kmem[donor][tier].nfree, __ATOMIC_RELAXED);
  if(n == 0) {
    release(&kmem[donor][tier].lock);
    return 0;
  }
  if(n > limit)
    n = limit;
  struct run *head = kmem[donor][tier].freelist;
  struct run *tail = head;
  for(int i = 1; i < n; i++)
    tail = tail->next;
  kmem[donor][tier].freelist = tail->next;
  __atomic_fetch_sub(&kmem[donor][tier].nfree, n, __ATOMIC_RELAXED);
  tail->next = 0;
  release(&kmem[donor][tier].lock);

  struct run *rest = head->next;
  if(rest) {
    acquire(&kmem[id][0].lock);
    tail->next = kmem[id][0].freelist;
    kmem[id][0].freelist = rest;
    __atomic_fetch_add(&kmem[id][0].nfree, n - 1, __ATOMIC_RELAXED);
    release(&kmem[id][0].lock);
  }
  return head;
}

// Put all of RAM on the free lists: 4 KiB pages first go to CPU 0 and are
// then spread so each CPU starts with KEEP_PAGES local pages.
void
kinit(void)
{
  for(int i = 0; i < NCPU; i++)
    for(int tier = 0; tier < 2; tier++)
      initlock(&kmem[i][tier].lock, "kmem");
  initlock(&supermem.lock, "supermem");
  freerange(end, (void *)SUPERBASE);
  for(uint64 pa = SUPERBASE; pa < PHYSTOP; pa += SUPERPGSIZE){
    struct run *r = (struct run *)pa;
    r->next = supermem.freelist;
    supermem.freelist = r;
  }
  for(int i = 1; i < NCPU; i++) {
    struct run *r = take(0, 1, i, KEEP_PAGES);
    if(r)
      put(i, 0, r);
  }
}

// Free every whole page in [pa_start, pa_end) (boot time only).
void
freerange(void *pa_start, void *pa_end)
{
  char *p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE){
    refs[pageindex((uint64)p)] = 1;
    kfree(p);
  }
}

// Drop one reference to the page at pa. When the last reference goes,
// the page returns to this CPU's free list (or, for a page inside the
// superpage pool, to that extent's live count).
void
kfree(void *pa)
{
  uint64 addr = (uint64)pa;
  int index = pageindex(addr);
  if(addr >= SUPERBASE){
    superput(addr, 1);
    return;
  }
  int old = __atomic_fetch_sub(&refs[index], 1, __ATOMIC_ACQ_REL);
  if(old < 1)
    panic("kfree: refcount");
  if(old > 1)
    return;
#if !XV6_ATTACK
  // Fill with junk to catch dangling refs (and to scrub old contents).
  memset(pa, 1, PGSIZE);
#endif
  struct run *r = (struct run*)pa;
  push_off();
  int id = cpuid();
  int tier = __atomic_load_n(&kmem[id][0].nfree, __ATOMIC_RELAXED) < KEEP_PAGES ? 0 : 1;
  put(id, tier, r);
  pop_off();
}

// Allocate one 4 KiB page with a reference count of 1, taking it from
// this CPU's hot list first, then by stealing from other CPUs.
// Returns 0 if memory is exhausted.
void *
kalloc(void)
{
  struct run *r;
  push_off();
  int id = cpuid();
  acquire(&kmem[id][0].lock);
  r = kmem[id][0].freelist;
  if(r) {
    kmem[id][0].freelist = r->next;
    __atomic_fetch_sub(&kmem[id][0].nfree, 1, __ATOMIC_RELAXED);
  }
  release(&kmem[id][0].lock);

  if(r == 0)
    r = take(id, 1, id, STEAL_BATCH);
  for(int off = 1; r == 0 && off < NCPU; off++)
    r = take((id + off) % NCPU, 1, id, STEAL_BATCH);
  for(int off = 1; r == 0 && off < NCPU; off++)
    r = take((id + off) % NCPU, 0, id, STEAL_BATCH);
  pop_off();
  if(r){
    __atomic_store_n(&refs[pageindex((uint64)r)], 1, __ATOMIC_RELAXED);
#if !XV6_ATTACK
    memset((char*)r, 5, PGSIZE); // fill with junk
#endif
  }
  return (void*)r;
}

// Free bytes for sysinfo(): all free 4 KiB pages plus whole free extents.
uint64
freemem(void)
{
  uint64 bytes = 0;
  for(int i = 0; i < NCPU; i++) {
    for(int tier = 0; tier < 2; tier++) {
      acquire(&kmem[i][tier].lock);
      for(struct run *r = kmem[i][tier].freelist; r; r = r->next)
        bytes += PGSIZE;
      release(&kmem[i][tier].lock);
    }
  }
  acquire(&supermem.lock);
  for(struct run *r = supermem.freelist; r; r = r->next)
    bytes += SUPERPGSIZE;
  release(&supermem.lock);
  return bytes;
}
