//
// File-system system calls.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"
#include "syscall.h"
#include "sandbox.h"

// Fetch the nth word-sized system call argument as a file descriptor
// and return both the descriptor and the corresponding struct file.
static int
argfd(int n, int *pfd, struct file **pf)
{
  int fd;
  struct file *f;

  argint(n, &fd);
  if(fd < 0 || fd >= NOFILE || (f=myproc()->ofile[fd]) == 0)
    return -1;
  if(pfd)
    *pfd = fd;
  if(pf)
    *pf = f;
  return 0;
}

// Allocate a file descriptor for the given file.
// Takes over file reference from caller on success.
static int
fdalloc(struct file *f)
{
  int fd;
  struct proc *p = myproc();

  for(fd = 0; fd < NOFILE; fd++){
    if(p->ofile[fd] == 0){
      p->ofile[fd] = f;
      return fd;
    }
  }
  return -1;
}

uint64
sys_dup(void)
{
  struct file *f;
  int fd;

  if(argfd(0, 0, &f) < 0)
    return -1;
  if((fd=fdalloc(f)) < 0)
    return -1;
  filedup(f);
  return fd;
}

static int
blocked(struct inode *ip, int writing)
{
  struct proc *p = myproc();
  if(writing && (p->restrictions & SB_READONLY))
    return 1;
  return ip == p->protected_ip && (writing || (p->restrictions & SB_HIDE));
}

uint64
sys_sbpolicy(void)
{
  struct proc *p = myproc();
  int mode;
  uint64 mask;
  struct inode *ip = 0;
  argint(0, &mode);
  argaddr(2, &mask);
  if(mode & ~(SB_READONLY | SB_FILE_RO | SB_HIDE))
    return -1;
  if(mode & (SB_FILE_RO | SB_HIDE)){
    struct file *f;
    if(argfd(1, 0, &f) < 0 || f->type != FD_INODE || f->ip->type != T_FILE)
      return -1;
    ip = f->ip;
    if(p->protected_ip && p->protected_ip != ip)
      return -1;
  }
  // Already mapped pages bypass syscall checks. Fail before changing policy.
  for(int i = 0; i < NVMA; i++){
    struct vma *v = &p->vmas[i];
    if(!v->used || (!(mode & SB_READONLY) && ip != v->f->ip))
      continue;
    if(((mode & SB_HIDE) && ip == v->f->ip) ||
       (v->flags == MAP_SHARED && (v->prot & PROT_WRITE)))
      return -1;
  }
  if(ip && !p->protected_ip)
    p->protected_ip = idup(ip);
  if(mode & SB_READONLY)
    mask |= SB_NAMESPACE;
  p->restrictions |= mode;
  p->denied |= (mask & ~SB_BIT(exit)) | SB_BIT(sbaudit);
  return 0;
}

uint64
sys_read(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  if(argfd(0, 0, &f) < 0)
    return -1;
  if(f->type == FD_INODE && blocked(f->ip, 0))
    return sbdeny(SYS_read);
  return fileread(f, p, n);
}

uint64
sys_write(void)
{
  struct file *f;
  int n;
  uint64 p;
  
  argaddr(1, &p);
  argint(2, &n);
  if(argfd(0, 0, &f) < 0)
    return -1;

  if(f->type == FD_INODE && blocked(f->ip, 1))
    return sbdeny(SYS_write);
  return filewrite(f, p, n);
}

uint64
sys_close(void)
{
  int fd;
  struct file *f;

  if(argfd(0, &fd, &f) < 0)
    return -1;
  myproc()->ofile[fd] = 0;
  fileclose(f);
  return 0;
}

uint64
sys_fstat(void)
{
  struct file *f;
  uint64 st; // user pointer to struct stat

  argaddr(1, &st);
  if(argfd(0, 0, &f) < 0)
    return -1;
  return filestat(f, st);
}

// Create the path new as a link to the same inode as old.
uint64
sys_link(void)
{
  char name[DIRSIZ], new[MAXPATH], old[MAXPATH];
  struct inode *dp, *ip;

  if(argstr(0, old, MAXPATH) < 0 || argstr(1, new, MAXPATH) < 0)
    return -1;

  begin_op();
  if((ip = namei(old)) == 0){
    end_op();
    return -1;
  }

  ilock(ip);
  if(ip->type == T_DIR){
    iunlockput(ip);
    end_op();
    return -1;
  }

  if(ip == myproc()->protected_ip){
    iunlockput(ip);
    end_op();
    return sbdeny(SYS_link);
  }
  ip->nlink++;
  iupdate(ip);
  iunlock(ip);

  if((dp = nameiparent(new, name)) == 0)
    goto bad;
  ilock(dp);
  if(dp->dev != ip->dev || dirlink(dp, name, ip->inum) < 0){
    iunlockput(dp);
    goto bad;
  }
  iunlockput(dp);
  iput(ip);

  end_op();

  return 0;

bad:
  ilock(ip);
  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return -1;
}

// Is the directory dp empty except for "." and ".." ?
static int
isdirempty(struct inode *dp)
{
  int off;
  struct dirent de;

  for(off=2*sizeof(de); off<dp->size; off+=sizeof(de)){
    if(readi(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
      panic("isdirempty: readi");
    if(de.inum != 0)
      return 0;
  }
  return 1;
}

uint64
sys_unlink(void)
{
  struct inode *ip, *dp;
  struct dirent de;
  char name[DIRSIZ], path[MAXPATH];
  uint off;

  if(argstr(0, path, MAXPATH) < 0)
    return -1;

  begin_op();
  if((dp = nameiparent(path, name)) == 0){
    end_op();
    return -1;
  }

  ilock(dp);

  // Cannot unlink "." or "..".
  if(namecmp(name, ".") == 0 || namecmp(name, "..") == 0)
    goto bad;

  if((ip = dirlookup(dp, name, &off)) == 0)
    goto bad;
  ilock(ip);

  if(ip == myproc()->protected_ip){
    iunlockput(ip);
    iunlockput(dp);
    end_op();
    return sbdeny(SYS_unlink);
  }
  if(ip->nlink < 1)
    panic("unlink: nlink < 1");
  if(ip->type == T_DIR && !isdirempty(ip)){
    iunlockput(ip);
    goto bad;
  }

  memset(&de, 0, sizeof(de));
  if(writei(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
    panic("unlink: writei");
  if(ip->type == T_DIR){
    dp->nlink--;
    iupdate(dp);
  }
  iunlockput(dp);

  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);

  end_op();

  return 0;

bad:
  iunlockput(dp);
  end_op();
  return -1;
}

static struct inode*
create(char *path, short type, short major, short minor)
{
  struct inode *ip, *dp;
  char name[DIRSIZ];

  if((dp = nameiparent(path, name)) == 0)
    return 0;

  ilock(dp);

  if((ip = dirlookup(dp, name, 0)) != 0){
    iunlockput(dp);
    ilock(ip);
    if(type == T_FILE && (ip->type == T_FILE || ip->type == T_DEVICE))
      return ip;
    iunlockput(ip);
    return 0;
  }

  if((ip = ialloc(dp->dev, type)) == 0){
    iunlockput(dp);
    return 0;
  }

  ilock(ip);
  ip->major = major;
  ip->minor = minor;
  ip->nlink = 1;
  iupdate(ip);

  if(type == T_DIR){  // Create . and .. entries.
    // No ip->nlink++ for ".": avoid cyclic ref count.
    if(dirlink(ip, ".", ip->inum) < 0 || dirlink(ip, "..", dp->inum) < 0)
      goto fail;
  }

  if(dirlink(dp, name, ip->inum) < 0)
    goto fail;

  if(type == T_DIR){
    // now that success is guaranteed:
    dp->nlink++;  // for ".."
    iupdate(dp);
  }

  iunlockput(dp);

  return ip;

 fail:
  // something went wrong. de-allocate ip.
  ip->nlink = 0;
  iupdate(ip);
  iunlockput(ip);
  iunlockput(dp);
  return 0;
}
// symlink(target, path): create a T_SYMLINK inode at path whose content is
// the NUL-terminated target string. The target need not exist.
uint64
sys_symlink(void)
{
  char target[MAXPATH], path[MAXPATH];
  struct inode *ip;

  if(argstr(0, target, MAXPATH) < 0 || argstr(1, path, MAXPATH) < 0)
    return -1;
  // namei("") would resolve to the cwd, so an empty target is meaningless.
  if(target[0] == 0)
    return -1;

  begin_op();
  if((ip = create(path, T_SYMLINK, 0, 0)) == 0){
    end_op();
    return -1;
  }
  if(writei(ip, 0, (uint64)target, 0, strlen(target) + 1) != strlen(target) + 1){
    iunlockput(ip);
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}
uint64
sys_open(void)
{
  char path[MAXPATH];
  int fd, omode;
  struct file *f;
  struct inode *ip;
  int n;

  argint(1, &omode);
  if((n = argstr(0, path, MAXPATH)) < 0)
    return -1;

  begin_op();

  if((omode & O_CREATE) && (myproc()->restrictions & SB_READONLY)){
    end_op();
    return sbdeny(SYS_open);
  }
  if(omode & O_CREATE){
    ip = create(path, T_FILE, 0, 0);
    if(ip == 0){
      end_op();
      return -1;
    }
  } else {
    if((ip = namei(path)) == 0){
      end_op();
      return -1;
    }
    ilock(ip);
    // Follow symbolic links (at most 10 levels, to catch cycles) unless
    // O_NOFOLLOW asks to open the link itself.
    for(int depth = 0; ip->type == T_SYMLINK && !(omode & O_NOFOLLOW); depth++){
      // One extra byte: the link body may have been rewritten through an
      // O_NOFOLLOW descriptor and is not guaranteed to end in NUL.
      char target[MAXPATH + 1];
      if(depth >= 10 || ip->size < 1 || ip->size > MAXPATH ||
         readi(ip, 0, (uint64)target, 0, ip->size) != ip->size){
        iunlockput(ip);
        end_op();
        return -1;
      }
      target[ip->size] = 0;
      if(target[0] == 0){
        iunlockput(ip);
        end_op();
        return -1;
      }
      iunlockput(ip);
      if((ip = namei(target)) == 0){
        end_op();
        return -1;
      }
      ilock(ip);
    }
    if(ip->type == T_DIR && omode != O_RDONLY){
      iunlockput(ip);
      end_op();
      return -1;
    }
  }

  if(ip->type != T_DEVICE && blocked(ip, omode & (O_WRONLY|O_RDWR|O_TRUNC))){
    iunlockput(ip);
    end_op();
    return sbdeny(SYS_open);
  }
  if(ip->type == T_DEVICE && (ip->major < 0 || ip->major >= NDEV)){
    iunlockput(ip);
    end_op();
    return -1;
  }

  if((f = filealloc()) == 0 || (fd = fdalloc(f)) < 0){
    if(f)
      fileclose(f);
    iunlockput(ip);
    end_op();
    return -1;
  }

  if(ip->type == T_DEVICE){
    f->type = FD_DEVICE;
    f->major = ip->major;
  } else {
    f->type = FD_INODE;
    f->off = 0;
  }
  f->ip = ip;
  f->readable = !(omode & O_WRONLY);
  f->writable = (omode & O_WRONLY) || (omode & O_RDWR);

  if((omode & O_TRUNC) && ip->type == T_FILE){
    itrunc(ip);
  }

  iunlock(ip);
  end_op();

  return fd;
}

uint64
sys_mkdir(void)
{
  char path[MAXPATH];
  struct inode *ip;

  begin_op();
  if(argstr(0, path, MAXPATH) < 0 || (ip = create(path, T_DIR, 0, 0)) == 0){
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_mknod(void)
{
  struct inode *ip;
  char path[MAXPATH];
  int major, minor;

  begin_op();
  argint(1, &major);
  argint(2, &minor);
  if((argstr(0, path, MAXPATH)) < 0 ||
     (ip = create(path, T_DEVICE, major, minor)) == 0){
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_chdir(void)
{
  char path[MAXPATH];
  struct inode *ip;
  struct proc *p = myproc();
  
  begin_op();
  if(argstr(0, path, MAXPATH) < 0 || (ip = namei(path)) == 0){
    end_op();
    return -1;
  }
  ilock(ip);
  if(ip->type != T_DIR){
    iunlockput(ip);
    end_op();
    return -1;
  }
  iunlock(ip);
  iput(p->cwd);
  end_op();
  p->cwd = ip;
  return 0;
}

uint64
sys_exec(void)
{
  char path[MAXPATH], *argv[MAXARG];
  int i;
  uint64 uargv, uarg;

  argaddr(1, &uargv);
  if(argstr(0, path, MAXPATH) < 0) {
    return -1;
  }
  memset(argv, 0, sizeof(argv));
  for(i=0;; i++){
    if(i >= NELEM(argv)){
      goto bad;
    }
    if(fetchaddr(uargv+sizeof(uint64)*i, (uint64*)&uarg) < 0){
      goto bad;
    }
    if(uarg == 0){
      argv[i] = 0;
      break;
    }
    argv[i] = kalloc();
    if(argv[i] == 0)
      goto bad;
    if(fetchstr(uarg, argv[i], PGSIZE) < 0)
      goto bad;
  }

  int ret = kexec(path, argv);

  for(i = 0; i < NELEM(argv) && argv[i] != 0; i++)
    kfree(argv[i]);

  return ret;

 bad:
  for(i = 0; i < NELEM(argv) && argv[i] != 0; i++)
    kfree(argv[i]);
  return -1;
}

uint64
sys_pipe(void)
{
  uint64 fdarray; // user pointer to array of two integers
  struct file *rf, *wf;
  int fd0, fd1;
  struct proc *p = myproc();

  argaddr(0, &fdarray);
  if(pipealloc(&rf, &wf) < 0)
    return -1;
  fd0 = -1;
  if((fd0 = fdalloc(rf)) < 0 || (fd1 = fdalloc(wf)) < 0){
    if(fd0 >= 0)
      p->ofile[fd0] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  if(copyout(p->pagetable, fdarray, (char*)&fd0, sizeof(fd0)) < 0 ||
     copyout(p->pagetable, fdarray+sizeof(fd0), (char *)&fd1, sizeof(fd1)) < 0){
    p->ofile[fd0] = 0;
    p->ofile[fd1] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  return 0;
}
// Find a free page-aligned virtual address range of `maplen` bytes inside
// [MMAPBASE, MMAPTOP) that does not overlap any active VMA of p.
// Allocates top-down so unmapped regions can be reused cleanly.
static uint64
vma_find_space(struct proc *p, uint64 maplen)
{
  if(maplen == 0 || maplen > MMAPTOP - MMAPBASE)
    return 0;

  uint64 end = MMAPTOP;
  for(;;){
    if(end < maplen || end - maplen < MMAPBASE)
      return 0;
    uint64 start = end - maplen;
    if(start < PGROUNDUP(p->sz) + PGSIZE)
      return 0;

    int overlap = 0;
    for(int i = 0; i < NVMA; i++){
      struct vma *v = &p->vmas[i];
      if(!v->used)
        continue;
      uint64 vstart = v->addr;
      uint64 vend = v->addr + PGROUNDUP(v->length);
      if(start < vend && end > vstart){
        // Jump below the conflicting VMA and re-check against all VMAs.
        end = vstart;
        overlap = 1;
        break;
      }
    }
    if(!overlap)
      return start;
  }
}

// mmap(addr, length, prot, flags, fd, offset):
// Record a new VMA without allocating physical pages or reading the file.
// Actual pages are faulted in lazily by vmfault().
uint64
sys_mmap(void)
{
  uint64 addr, length, offset;
  int prot, flags, fd;
  struct file *f;
  struct proc *p = myproc();

  argaddr(0, &addr);
  argaddr(1, &length);
  argint(2, &prot);
  argint(3, &flags);
  if(argfd(4, &fd, &f) < 0)
    return (uint64)-1;
  argaddr(5, &offset);

  // Lab contract: kernel chooses address (addr == 0), offset page-aligned.
  if(addr != 0 || length == 0 || (offset % PGSIZE) != 0)
    return (uint64)-1;
  if(f->type != FD_INODE)
    return (uint64)-1;
  if(blocked(f->ip, flags == MAP_SHARED && (prot & PROT_WRITE)))
    return sbdeny(SYS_mmap);
  if(flags != MAP_SHARED && flags != MAP_PRIVATE)
    return (uint64)-1;
  if(prot == 0 || (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) != 0)
    return (uint64)-1;
  if((prot & PROT_READ) && !f->readable)
    return (uint64)-1;
  // MAP_SHARED + PROT_WRITE requires a writable fd;
  // MAP_PRIVATE + PROT_WRITE is allowed on an O_RDONLY fd (writes stay private).
  if(flags == MAP_SHARED && (prot & PROT_WRITE) && !f->writable)
    return (uint64)-1;
  if(length > MMAPTOP - MMAPBASE)
    return (uint64)-1;

  uint64 maplen = PGROUNDUP(length);
  uint64 va = vma_find_space(p, maplen);
  if(va == 0)
    return (uint64)-1;

  struct vma *slot = 0;
  for(int i = 0; i < NVMA; i++){
    if(!p->vmas[i].used){
      slot = &p->vmas[i];
      break;
    }
  }
  if(slot == 0)
    return (uint64)-1;

  slot->used = 1;
  slot->addr = va;
  slot->length = length;
  slot->prot = prot;
  slot->flags = flags;
  slot->f = filedup(f);   // keep struct file alive even after close(fd)
  slot->offset = offset;

  return va;
}

// Write one dirty MAP_SHARED page at physical address `pa` back to its file.
// Caps the write at ip->size so partial tail pages do not extend the file,
// and chunks writes to stay within MAXOPBLOCKS per log transaction.
static void
vma_writeback_page(struct vma *v, uint64 va, uint64 pa)
{
  uint64 file_off = v->offset + (va - v->addr);
  // Same safe per-transaction chunk size as filewrite() in kernel/file.c.
  uint64 max = ((MAXOPBLOCKS - 1 - 1 - 2) / 2) * BSIZE;

  for(uint64 written = 0; written < PGSIZE; ){
    begin_op();
    ilock(v->f->ip);
    if(file_off + written >= v->f->ip->size){
      iunlock(v->f->ip);
      end_op();
      break;
    }
    uint64 remain = v->f->ip->size - (file_off + written);
    uint64 n = PGSIZE - written;
    if(n > remain)
      n = remain;
    if(n > max)
      n = max;
    // user_src = 0: write directly from kernel physical address `pa`,
    // avoiding copyin/vmfault recursion while holding ilock.
    int r = writei(v->f->ip, 0, pa + written, file_off + written, n);
    iunlock(v->f->ip);
    end_op();
    if(r <= 0)
      break;
    written += r;
  }
}

// Unmap [addr, addr + PGROUNDUP(length)) from one VMA of process p.
// Supports unmapping from the start, from the end, or the entire VMA.
// Writes back dirty (PTE_D) MAP_SHARED pages before unmapping.
int
vma_unmap(struct proc *p, uint64 addr, uint64 length)
{
  if((addr % PGSIZE) != 0 || length == 0)
    return -1;
  uint64 unmap_len = PGROUNDUP(length);
  if(addr + unmap_len < addr)
    return -1;
  uint64 unmap_end = addr + unmap_len;

  struct vma *v = 0;
  for(int i = 0; i < NVMA; i++){
    if(!p->vmas[i].used)
      continue;
    uint64 vstart = p->vmas[i].addr;
    uint64 vend = vstart + PGROUNDUP(p->vmas[i].length);
    if(addr >= vstart && unmap_end <= vend){
      v = &p->vmas[i];
      break;
    }
  }
  if(v == 0)
    return -1;

  uint64 vstart = v->addr;
  uint64 vend = vstart + PGROUNDUP(v->length);
  // Disallow punching a hole in the middle of a VMA.
  if(addr != vstart && unmap_end != vend)
    return -1;

  // Walk every page in the unmap range.
  for(uint64 va = addr; va < unmap_end; va += PGSIZE){
    pte_t *pte = walk(p->pagetable, va, 0);
    if(pte == 0 || (*pte & PTE_V) == 0)
      continue;  // never faulted in (lazy); nothing to write back or free

    // Only MAP_SHARED pages actually modified (hardware PTE_D == 1) are
    // written back to disk.
    if(v->flags == MAP_SHARED && (*pte & PTE_D)){
      vma_writeback_page(v, va, PTE2PA(*pte));
    }

    // Clear PTE, flush TLB, and drop one physical-page reference via kfree().
    uvmunmap(p->pagetable, va, 1, 1);
  }

  // Shrink or release the VMA descriptor.
  if(addr == vstart && unmap_end == vend){
    struct file *f = v->f;
    v->used = 0;
    v->f = 0;
    fileclose(f);
  } else if(addr == vstart){
    v->addr = unmap_end;
    v->offset += unmap_len;
    v->length = (v->length > unmap_len) ? (v->length - unmap_len) : 0;
  } else {
    // unmap_end == vend: trim tail
    v->length = addr - vstart;
  }

  return 0;
}

// Unmap all active VMAs of process p (called on kexit and kexec).
// Caller must NOT hold any spinlock because writeback and fileclose sleep.
void
vma_exit(struct proc *p)
{
  for(int i = 0; i < NVMA; i++){
    if(p->vmas[i].used){
      vma_unmap(p, p->vmas[i].addr, PGROUNDUP(p->vmas[i].length));
    }
  }
}

uint64
sys_munmap(void)
{
  uint64 addr, length;
  argaddr(0, &addr);
  argaddr(1, &length);
  return vma_unmap(myproc(), addr, length);
}