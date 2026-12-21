// Opaque storage, initialized to zero. Only Rust accesses queue contents.
struct rxqueue {
  uint64 words[18];
};
int rust_memcheck(uint64);
uint64 rust_pending(const struct rxqueue *);
int rust_enqueue(struct rxqueue *, uint32, uint16, const void *, uint64);
void rust_drain(struct rxqueue *);
void *rust_take(struct rxqueue *);
int rust_deliver(void *, pagetable_t, uint64, uint64, uint64, uint64);
uint64 rust_fault(pagetable_t, uint64, struct inode *, uint, int);
