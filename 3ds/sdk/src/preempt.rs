// SPDX-License-Identifier: GPL-3.0-only
//! Optional round-robin compute batches. Only the worker uses the private timer.

use core::ffi::c_void;

pub type Callback = unsafe extern "C" fn(usize, usize);
pub const MAX_TASKS: usize = 8;
pub const MIN_STACK: usize = 4096;
pub const MIN_QUANTUM_US: u32 = 100;

#[derive(Clone, Copy)]
#[repr(C)]
pub struct Task {
    pub callback: Option<Callback>,
    pub arg0: usize,
    pub arg1: usize,
    pub stack: *mut c_void,
    pub stack_bytes: u32,
}

fn timer_ticks(quantum_us: u32, scale: u32) -> Option<u32> {
    if quantum_us < MIN_QUANTUM_US {
        return None;
    }
    quantum_us.checked_mul(scale)
}

fn valid(tasks: &[Task], writable: impl Fn(usize, usize) -> bool) -> bool {
    if !(2..=MAX_TASKS).contains(&tasks.len()) {
        return false;
    }
    let first = tasks.as_ptr().addr();
    let last = first + core::mem::size_of_val(tasks);
    for (i, task) in tasks.iter().enumerate() {
        let start = task.stack.addr();
        let size = task.stack_bytes as usize;
        let Some(end) = start.checked_add(size) else {
            return false;
        };
        if task.callback.is_none()
            || start == 0
            || (start | size) & 7 != 0
            || size < MIN_STACK
            || !writable(start, end)
            || (start < last && first < end)
            || tasks[..i].iter().any(|other| {
                let base = other.stack.addr();
                base < end && start < base + other.stack_bytes as usize
            })
        {
            return false;
        }
    }
    true
}

#[cfg(target_arch = "arm")]
pub use arm::start_preemptive;

#[cfg(target_arch = "arm")]
mod arm {
    use super::*;
    use crate::{hw, mmu, mp};
    use core::mem::{offset_of, size_of};
    use core::ptr::null_mut;

    core::arch::global_asm!(include_str!("preempt.S"), options(raw));

    unsafe extern "C" {
        static __d3_preempt_vectors: u8;
        static __d3_stack: u8;
        fn __d3_mp_run_batch(arg0: usize, arg1: usize);
        fn __d3_mp_batch_run();
    }

    // SRS saves the interrupted PC and status. The integer frame may be
    // only word-aligned inside a function. The VFP area is always aligned.
    #[repr(C)]
    struct Registers {
        r: [u32; 13],
        lr: u32,
        pc: u32,
        cpsr: u32,
    }

    #[repr(C, align(8))]
    struct Frame {
        registers: *mut Registers,
        fpscr: u32,
        fpexc: u32,
        padding: u32,
        d: [u64; 16],
        regs: Registers,
    }

    #[repr(C, align(32))]
    struct Plan {
        stacks: [*mut Frame; MAX_TASKS],
        current: u32,
        dispatcher: *mut u32,
        load: u32,
        control: u32,
    }

    const _: () = {
        assert!(size_of::<Task>() == 20);
        assert!(size_of::<Frame>() == 208);
        assert!(offset_of!(Frame, regs) == 144);
        assert!(offset_of!(Registers, pc) == 56);
        assert!(offset_of!(Plan, current) == 32);
        assert!(offset_of!(Plan, dispatcher) == 36);
        assert!(offset_of!(Plan, load) == 40);
        assert!(offset_of!(Plan, control) == 44);
    };

    impl Plan {
        const EMPTY: Self = Self {
            stacks: [null_mut(); MAX_TASKS],
            current: 0,
            dispatcher: null_mut(),
            load: 0,
            control: 0,
        };
    }

    #[unsafe(no_mangle)]
    #[unsafe(link_section = ".bss.d3_private.preempt")]
    static mut __d3_preempt_plan: Plan = Plan::EMPTY;

    // Called only after dispatch has reserved the worker. Descriptors may be
    // reused as soon as submission returns. Switches need no heap or SDK calls.
    unsafe fn prepare(tasks: &[Task], load: u32, divider: u32) {
        let mut plan = Plan {
            current: MAX_TASKS as u32 - 1,
            load,
            control: (divider << 8) | 5,
            ..Plan::EMPTY
        };
        for (slot, task) in plan.stacks.iter_mut().zip(tasks) {
            unsafe {
                let top = task.stack.byte_add(task.stack_bytes as usize);
                let frame = top.cast::<Frame>().sub(1);
                frame.write_bytes(0, 1);
                (*frame).registers = &raw mut (*frame).regs;
                (*frame).fpscr = 0x0300_0000;
                (*frame).fpexc = 0x4000_0000;
                (*frame).regs.r[0] = task.arg0 as u32;
                (*frame).regs.r[1] = task.arg1 as u32;
                (*frame).regs.r[2] = task.callback.unwrap() as usize as u32;
                (*frame).regs.pc = __d3_mp_batch_run as *const () as u32;
                // SVC in ARM state, IRQ enabled. BLX preserves the callback's Thumb bit.
                (*frame).regs.cpsr = 0x153;
                *slot = frame;
            }
        }
        unsafe { (&raw mut __d3_preempt_plan).write(plan) };
        hw::dmb();
    }

    /// Submit 2 to 8 compute tasks as one job. Poll and join the entire batch.
    /// # Safety
    /// Pass a readable array of count descriptors. Each task needs its own
    /// writable FCRAM stack with 256 bytes of interrupt headroom. Keep stacks
    /// and data exclusively owned until join. Callbacks must obey start_excore's
    /// rules, cannot depend on one another and can be interrupted at any time.
    #[unsafe(export_name = "d3_mp_start_preemptive")]
    pub unsafe extern "C" fn start_preemptive(
        core_id: u32,
        tasks: *const Task,
        count: u32,
        quantum_us: u32,
    ) -> bool {
        hw::core0();
        if core_id != 1
            || tasks.is_null()
            || !tasks.is_aligned()
            || !(2..=MAX_TASKS as u32).contains(&count)
            || mp::running()
        {
            return false;
        }
        let (divider, scale) = hw::timer_config();
        let Some(load) = timer_ticks(quantum_us, scale) else {
            return false;
        };
        let tasks = unsafe { core::slice::from_raw_parts(tasks, count as usize) };
        let ext = mmu::EXTENDED_FCRAM_BASE;
        let limit = ext + mmu::extended_fcram_size();
        if !valid(tasks, |start, end| {
            (start >= mmu::readonly_end() && end <= (&raw const __d3_stack).addr())
                || (start >= ext && end <= limit)
        }) {
            return false;
        }
        mp::dispatch(
            core_id,
            __d3_mp_run_batch,
            0,
            0,
            &raw const __d3_preempt_vectors,
            || unsafe { prepare(tasks, load, divider) },
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe extern "C" fn compute(_: usize, _: usize) {}

    fn task(address: usize) -> Task {
        Task {
            callback: Some(compute),
            stack: address as *mut c_void,
            stack_bytes: MIN_STACK as u32,
            arg0: 0,
            arg1: 0,
        }
    }

    #[test]
    fn check_all_stacks_before_submission() {
        let check = |list: &[Task]| valid(list, |_, _| true);
        let mut list: [Task; MAX_TASKS + 1] = core::array::from_fn(|i| task(MIN_STACK * (i + 1)));
        assert!(check(&list[..MAX_TASKS]));
        assert!(!check(&list));
        assert!(!check(&list[..1]));
        assert!(!valid(&list[..2], |_, end| end <= 2 * MIN_STACK));
        for address in [0, 7, MIN_STACK - 8, MIN_STACK + 8, usize::MAX - 7] {
            assert!(!check(&[list[0], task(address)]));
        }
        list[2].stack = list.as_mut_ptr().cast();
        assert!(!check(&list[..3]));
        list[1].stack_bytes -= 8;
        assert!(!check(&list[..2]));
        list[1].stack_bytes += 9;
        assert!(!check(&list[..2]));
        list[1].stack_bytes -= 1;
        list[1].callback = None;
        assert!(!check(&list[..2]));
    }

    #[test]
    fn timer_limits_on_both_clock_profiles() {
        assert_eq!(timer_ticks(99, 1), None);
        assert_eq!(timer_ticks(100, 1), Some(100));
        assert_eq!(timer_ticks(1000, 2), Some(2000));
        assert_eq!(timer_ticks(u32::MAX, 2), None);
    }
}
