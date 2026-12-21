// Host-only stand-ins for the C ABI. Each test gets independent counters.
use super::{Ptr, PAGE};
use std::alloc::{alloc, dealloc, Layout};
use std::cell::Cell;
use std::ptr::null_mut;

thread_local! {
    static LIVE: Cell<i32> = const { Cell::new(0) };
    static FAIL: Cell<&'static str> = const { Cell::new("") };
}

fn layout() -> Layout {
    Layout::from_size_align(PAGE, PAGE).unwrap()
}

pub(super) unsafe fn kalloc() -> *mut u8 {
    if FAIL.get() == "alloc" {
        return null_mut();
    }
    let ptr = unsafe { alloc(layout()) };
    assert!(!ptr.is_null());
    unsafe { ptr.write_bytes(0xa5, PAGE) };
    LIVE.set(LIVE.get() + 1);
    ptr
}

pub(super) unsafe fn kfree(ptr: *mut u8) {
    LIVE.set(LIVE.get() - 1);
    unsafe { dealloc(ptr, layout()) };
}

pub(super) unsafe fn ilock(_: Ptr) {}
pub(super) unsafe fn iunlock(_: Ptr) {}
pub(super) unsafe fn readi(_: Ptr, _: i32, _: usize, _: u32, _: u32) -> i32 {
    if FAIL.get() == "read" {
        -1
    } else {
        0
    }
}
pub(super) unsafe fn mappages(_: Ptr, _: usize, _: usize, _: usize, _: i32) -> i32 {
    if FAIL.get() == "map" {
        -1
    } else {
        0
    }
}
pub(super) unsafe fn copyout(_: Ptr, _: usize, _: *const u8, _: usize) -> i32 {
    if FAIL.get() == "copy" {
        -1
    } else {
        0
    }
}

#[test]
fn fault_releases_failures_and_transfers_success() {
    for failure in ["alloc", "read", "map", ""] {
        FAIL.set(failure);
        let pa = unsafe { super::rust_fault(null_mut(), 0, null_mut(), 0, 0) };
        if failure.is_empty() {
            assert_ne!(pa, 0);
            assert_eq!(LIVE.get(), 1);
            unsafe { kfree(pa as *mut u8) };
        } else {
            assert_eq!(pa, 0);
        }
        assert_eq!(LIVE.get(), 0);
    }
}

#[test]
fn recv_consumes_page_even_if_copyout_fails() {
    let mut q = super::Queue {
        slots: [const { None }; super::DEPTH],
        head: 0,
        count: 0,
    };
    for failure in ["copy", ""] {
        FAIL.set(failure);
        let data = [1u8, 2];
        assert_eq!(
            unsafe { super::rust_enqueue(&mut q, 1, 2, data.as_ptr(), 2) },
            1
        );
        let token = super::rust_take(&mut q);
        assert_eq!(LIVE.get(), 1);
        let n = unsafe { super::rust_deliver(token, null_mut(), 0, 0, 0, 1) };
        assert_eq!(n, if failure.is_empty() { 1 } else { -1 });
        assert_eq!(LIVE.get(), 0);
    }
}

#[test]
fn zero_fill_and_queue_drain() {
    assert_eq!(super::rust_memcheck(18 * 8), 0);
    assert_eq!(LIVE.get(), 0);
}
