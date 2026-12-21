#![cfg_attr(not(test), no_std)]
#![deny(unsafe_op_in_unsafe_fn)]

use core::{ffi::c_void, mem, ptr::NonNull};

const PAGE: usize = 4096;
const DEPTH: usize = 16;
const MAX_DATA: usize = 1472;

type Ptr = *mut c_void;

#[cfg(test)]
mod tests;
#[cfg(test)]
use tests::*;

#[cfg(not(test))]
unsafe extern "C" {
    fn kalloc() -> *mut u8;
    fn kfree(page: *mut u8);
    fn ilock(ip: Ptr);
    fn iunlock(ip: Ptr);
    fn readi(ip: Ptr, user: i32, dst: usize, offset: u32, len: u32) -> i32;
    fn mappages(pt: Ptr, va: usize, size: usize, pa: usize, perm: i32) -> i32;
    fn copyout(pt: Ptr, dst: usize, src: *const u8, len: usize) -> i32;
}

// One exclusive 4 KiB allocation. No Clone/Copy and no public raw constructor.
#[repr(transparent)]
struct OwnedPage(NonNull<u8>);

impl OwnedPage {
    fn new() -> Option<Self> {
        // SAFETY: kalloc returns null or one fresh, aligned kernel page.
        let page = Self(NonNull::new(unsafe { kalloc() })?);
        unsafe { page.0.as_ptr().write_bytes(0, PAGE) };
        Some(page)
    }

    fn transfer(self) -> *mut u8 {
        let ptr = self.0.as_ptr();
        mem::forget(self);
        ptr
    }
}

impl Drop for OwnedPage {
    fn drop(&mut self) {
        // SAFETY: the page has not been transferred or shared.
        unsafe { kfree(self.0.as_ptr()) }
    }
}

// SAFETY: C supplies a live VMA inode, an unmapped page-aligned VA and
// the current process's page table. No inode lock is held on entry.
#[no_mangle]
pub unsafe extern "C" fn rust_fault(pt: Ptr, va: usize, ip: Ptr, offset: u32, perm: i32) -> usize {
    let Some(page) = OwnedPage::new() else {
        return 0;
    };
    let pa = page.0.as_ptr() as usize;
    let n = unsafe {
        ilock(ip);
        let result = readi(ip, 0, pa, offset, PAGE as u32);
        iunlock(ip);
        result
    };
    if n < 0 || unsafe { mappages(pt, va, PAGE, pa, perm) } != 0 {
        return 0; // Drop on both error paths
    }
    page.transfer() as usize
}

#[repr(C)]
struct Packet {
    src: u32,
    sport: u16,
    len: u16,
    data: [u8; MAX_DATA],
}
const _: () = assert!(mem::size_of::<Packet>() <= PAGE);

// C provides zero-initialized storage and holds the UDP lock for every
// queue operation. Option<OwnedPage> uses the null pointer niche.
#[repr(C)]
pub struct Queue {
    slots: [Option<OwnedPage>; DEPTH],
    head: usize,
    count: usize,
}

impl Queue {
    fn pop(&mut self) -> Option<OwnedPage> {
        if self.count == 0 {
            return None;
        }
        let slot = self.head % DEPTH;
        self.head = (slot + 1) % DEPTH;
        self.count -= 1;
        self.slots[slot].take()
    }
}

#[no_mangle]
pub extern "C" fn rust_pending(q: &Queue) -> usize {
    q.count
}

// SAFETY: data points to len readable bytes in the validated RX frame.
#[no_mangle]
pub unsafe extern "C" fn rust_enqueue(
    q: &mut Queue,
    src: u32,
    sport: u16,
    data: *const u8,
    len: usize,
) -> i32 {
    if q.count >= DEPTH || len > MAX_DATA {
        return 0;
    }
    let Some(page) = OwnedPage::new() else {
        return 0;
    };
    // SAFETY: the exclusive page is zeroed, aligned and large enough.
    let pkt = unsafe { &mut *page.0.as_ptr().cast::<Packet>() };
    pkt.src = src;
    pkt.sport = sport;
    pkt.len = len as u16;
    unsafe { pkt.data.as_mut_ptr().copy_from_nonoverlapping(data, len) };
    q.slots[(q.head + q.count) % DEPTH] = Some(page);
    q.count += 1;
    1
}

#[no_mangle]
pub extern "C" fn rust_drain(q: &mut Queue) {
    while q.pop().is_some() {}
}

#[no_mangle]
pub extern "C" fn rust_take(q: &mut Queue) -> *mut u8 {
    q.pop().map_or(core::ptr::null_mut(), OwnedPage::transfer)
}

// SAFETY: C returns the unique token from rust_take once, after releasing
// the UDP lock. copyout may fault and sleep, so it cannot run under that lock.
#[no_mangle]
pub unsafe extern "C" fn rust_deliver(
    token: *mut u8,
    pt: Ptr,
    src: usize,
    sport: usize,
    buf: usize,
    max: usize,
) -> i32 {
    let Some(ptr) = NonNull::new(token) else {
        return -1;
    };
    let page = OwnedPage(ptr);
    let pkt = unsafe { &*page.0.as_ptr().cast::<Packet>() };
    let n = max.min(pkt.len as usize);
    unsafe {
        if copyout(pt, src, (&raw const pkt.src).cast(), 4) < 0
            || copyout(pt, sport, (&raw const pkt.sport).cast(), 2) < 0
            || (n != 0 && copyout(pt, buf, pkt.data.as_ptr(), n) < 0)
        {
            return -1;
        }
    }
    n as i32
}

// Exercise automatic cleanup before secondary CPUs or devices can allocate.
// The caller compares free memory before and after this entire test.
#[no_mangle]
pub extern "C" fn rust_memcheck(storage: usize) -> i32 {
    if storage != mem::size_of::<Queue>() || mem::align_of::<Queue>() != 8 {
        return -1;
    }
    for _ in 0..128 {
        let Some(page) = OwnedPage::new() else {
            return -1;
        };
        // SAFETY: this page is private throughout the test.
        unsafe {
            let p = page.0.as_ptr();
            for i in 0..PAGE {
                if p.add(i).read_volatile() != 0 {
                    return -1;
                }
            }
            p.write_volatile(0xab);
        }
    }
    let mut q = Queue {
        slots: [const { None }; DEPTH],
        head: 0,
        count: 0,
    };
    let data = [1u8];
    for i in 0..=DEPTH {
        let ok = unsafe { rust_enqueue(&mut q, 0, 0, data.as_ptr(), 1) };
        if ok != (i < DEPTH) as i32 {
            return -1;
        }
    }
    drop(q.pop());
    rust_drain(&mut q);
    if q.count == 0 {
        0
    } else {
        -1
    }
}
