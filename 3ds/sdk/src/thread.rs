// SPDX-License-Identifier: GPL-3.0-only
//! Cooperative core 0 threads. The application owns every child stack.
//! There is no timer interrupt, heap allocation or implicit event dispatch.

use core::ffi::c_void;

pub type Entry = unsafe extern "C" fn(*mut c_void);
pub type Id = u32;
pub const MIN_STACK: usize = 4096;
const COUNT: usize = 16;

// Keep resumable contexts separate from the run queue. No Rust reference to
// either a child stack or the queue may live across a stack switch.
#[derive(Clone, Copy)]
struct Thread {
    id: Id,
    start: usize,
    end: usize,
    wake: u64,
    waiting: Id,
    finished: bool,
}

impl Thread {
    const FREE: Self = Self {
        id: 0,
        start: 0,
        end: 0,
        wake: 0,
        waiting: 0,
        finished: false,
    };
}

struct Scheduler {
    threads: [Thread; COUNT],
    current: usize,
    last_id: Id,
    last_time: u32,
    elapsed: u64,
}

impl Scheduler {
    const fn new() -> Self {
        let mut threads = [Thread::FREE; COUNT];
        threads[0].id = 1;
        Self {
            threads,
            current: 0,
            last_id: 1,
            last_time: 0,
            elapsed: 0,
        }
    }

    fn index(&self, id: Id) -> Option<usize> {
        self.threads.iter().position(|t| id != 0 && t.id == id)
    }

    fn create(&mut self, start: usize, size: usize) -> Option<usize> {
        if start == 0 || start & 7 != 0 || size < MIN_STACK || size & 7 != 0 {
            return None;
        }
        let end = start.checked_add(size)?;
        if self.threads.iter().any(|t| start < t.end && t.start < end) {
            return None;
        }
        let index = self.threads.iter().position(|t| t.id == 0)?;
        loop {
            self.last_id = self.last_id.wrapping_add(1).max(2);
            if self.index(self.last_id).is_none() {
                break;
            }
        }
        self.threads[index] = Thread {
            id: self.last_id,
            start,
            end,
            ..Thread::FREE
        };
        Some(index)
    }

    fn update(&mut self, now: u32) {
        self.elapsed += now.wrapping_sub(self.last_time) as u64;
        self.last_time = now;
    }

    fn sleep(&mut self, now: u32, ms: u32) {
        self.update(now);
        self.threads[self.current].wake = self.elapsed + u64::from(ms) * 1000;
    }

    fn next(&mut self, now: u32) -> Option<usize> {
        self.update(now);
        for offset in 1..=COUNT {
            let index = (self.current + offset) % COUNT;
            let task = &self.threads[index];
            if task.id == 0 || task.finished || self.elapsed < task.wake {
                continue;
            }
            if task.waiting != 0 && !self.ready(task.waiting) {
                continue;
            }
            self.current = index;
            return Some(index);
        }
        None
    }

    fn ready(&self, id: Id) -> bool {
        self.index(id)
            .is_some_and(|index| self.threads[index].finished)
    }

    fn begin_join(&mut self, id: Id) -> Option<usize> {
        let target = self.index(id)?;
        // Main is not joinable. One owner reaps each child. Reject a cycle
        // before blocking the caller, even across multiple waiting threads.
        if target == 0 || self.threads.iter().any(|t| t.waiting == id) {
            return None;
        }
        let mut cursor = target;
        loop {
            if cursor == self.current {
                return None;
            }
            let next = self.threads[cursor].waiting;
            if next == 0 {
                break;
            }
            cursor = self.index(next)?;
        }
        self.threads[self.current].waiting = id;
        Some(target)
    }

    fn reap(&mut self, index: usize) {
        debug_assert!(self.threads[index].finished);
        debug_assert_eq!(self.threads[self.current].waiting, self.threads[index].id);
        self.threads[index] = Thread::FREE;
        self.threads[self.current].waiting = 0;
    }
}

#[cfg(target_arch = "arm")]
pub use arm::*;

#[cfg(target_arch = "arm")]
mod arm {
    use super::*;
    use crate::{events, exec, hw};
    use core::{arch::global_asm, ptr};

    global_asm!(include_str!("thread.S"), options(raw));
    unsafe extern "C" {
        fn __d3_thread_switch(previous: *mut *mut u32, next: *mut u32);
        fn __d3_thread_prepare(top: *mut u32, entry: Entry, argument: *mut c_void) -> *mut u32;
    }

    static mut QUEUE: Scheduler = Scheduler::new();
    static mut SP: [*mut u32; COUNT] = [ptr::null_mut(); COUNT];

    fn queue<T>(f: impl FnOnce(&mut Scheduler) -> T) -> T {
        // Only the foreground accesses the queue. Interrupts do not schedule.
        hw::core0();
        f(unsafe { &mut *(&raw mut QUEUE) })
    }

    /// Create a runnable child and return its ID or zero on failure.
    /// # Safety
    /// The caller must provide a dedicated writable stack, distinct from the
    /// main stack, and keep it and the argument alive until a successful join.
    /// The entry must respect the stack limit and return normally.
    #[unsafe(export_name = "d3_thread_create")]
    pub unsafe extern "C" fn create(
        entry: Option<Entry>,
        argument: *mut c_void,
        stack: *mut u8,
        bytes: u32,
    ) -> Id {
        hw::core0();
        let Some(entry) = entry else { return 0 };
        if events::exiting() || exec::busy() {
            return 0;
        }
        queue(|q| {
            let Some(index) = q.create(stack.addr(), bytes as usize) else {
                return 0;
            };
            unsafe {
                SP[index] = __d3_thread_prepare(stack.add(bytes as usize).cast(), entry, argument);
            }
            q.threads[index].id
        })
    }

    #[unsafe(export_name = "d3_thread_current")]
    pub extern "C" fn current() -> Id {
        queue(|q| q.threads[q.current].id)
    }

    fn switch() {
        let (previous, next) = queue(|q| {
            let previous = q.current;
            loop {
                let now = hw::now();
                if let Some(index) = q.next(now) {
                    #[cfg(feature = "usb-debug")]
                    crate::debug::scheduled(q.threads[index].id, now);
                    return (previous, index);
                }
                core::hint::spin_loop();
            }
        });
        if previous != next {
            unsafe { __d3_thread_switch(&raw mut SP[previous], SP[next]) };
        }
    }

    #[unsafe(export_name = "d3_thread_yield")]
    pub extern "C" fn yield_now() {
        hw::core0();
        switch();
    }

    #[unsafe(export_name = "d3_thread_sleep")]
    pub extern "C" fn sleep(milliseconds: u32) {
        queue(|q| q.sleep(hw::now(), milliseconds));
        switch();
    }

    #[unsafe(export_name = "d3_thread_ready")]
    pub extern "C" fn ready(id: Id) -> bool {
        queue(|q| q.ready(id))
    }

    #[unsafe(export_name = "d3_thread_join")]
    pub extern "C" fn join(id: Id) -> bool {
        let Some(target) = queue(|q| q.begin_join(id)) else {
            return false;
        };
        if !ready(id) {
            switch();
        }
        queue(|q| q.reap(target));
        true
    }

    #[unsafe(no_mangle)]
    extern "C" fn __d3_thread_finish() -> ! {
        queue(|q| q.threads[q.current].finished = true);
        switch();
        unreachable!()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_robin_sleep_and_wrap() {
        let mut q = Scheduler::new();
        let one = q.create(0x1000, MIN_STACK).unwrap();
        let two = q.create(0x2000, MIN_STACK).unwrap();
        assert_eq!(q.next(u32::MAX - 499), Some(one));
        q.sleep(u32::MAX - 499, 1);
        assert_eq!(q.next(0), Some(two));
        q.sleep(0, 1);
        assert_eq!(q.next(0), Some(0));
        q.sleep(0, 2);
        assert_eq!(q.next(499), None);
        assert_eq!(q.next(500), Some(one));
        assert_eq!(q.next(1000), Some(two));
        assert_eq!(q.next(2000), Some(0));
        q.sleep(2000, u32::MAX);
        assert_eq!(q.next(2000), Some(one));
        assert_eq!(q.next(2000), Some(two));
        assert_eq!(q.next(2000), Some(one));
    }

    #[test]
    fn stack_lifetime_and_join_cycles() {
        let mut q = Scheduler::new();
        assert!(q.create(0, MIN_STACK).is_none());
        assert!(q.create(1, MIN_STACK).is_none());
        assert!(q.create(8, MIN_STACK - 8).is_none());
        assert!(q.create(usize::MAX - 7, MIN_STACK).is_none());
        let a = q.create(0x1000, MIN_STACK).unwrap();
        let b = q.create(0x2000, MIN_STACK).unwrap();
        let first = q.threads[a].id;
        let second = q.threads[b].id;
        assert!(!q.ready(0));
        assert_eq!(q.begin_join(1), None);
        assert_eq!(q.next(0), Some(a));
        assert_eq!(q.begin_join(first), None);
        assert_eq!(q.begin_join(second), Some(b));
        assert_eq!(q.next(1), Some(b));
        assert_eq!(q.begin_join(first), None);
        assert_eq!(q.next(1), Some(0));
        assert_eq!(q.begin_join(second), None);
        assert_eq!(q.begin_join(first), Some(a));
        assert_eq!(q.next(2), Some(b));
        q.threads[b].finished = true;
        assert!(q.ready(second));
        assert!(q.create(0x1800, MIN_STACK).is_none());
        assert_eq!(q.next(3), Some(a));
        q.reap(b);
        assert!(!q.ready(second));
        q.threads[a].finished = true;
        assert_eq!(q.next(4), Some(0));
        q.reap(a);
        assert!(q.create(0x1000, MIN_STACK).is_some());
        assert_eq!(q.begin_join(first), None);
    }
}
