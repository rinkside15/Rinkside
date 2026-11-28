//! CPU time and memory of a process, and the machine's busy time (Windows; elsewhere none).

#[derive(Clone, Copy, Debug, Default)]
pub struct Sample {
    /// User + kernel CPU time.
    pub cpu_ms: f64,
    pub working_set: u64,
    pub private: u64,
}

#[cfg(windows)]
mod imp {
    use super::Sample;
    use windows_sys::Win32::Foundation::{CloseHandle, FILETIME, HANDLE};
    use windows_sys::Win32::System::ProcessStatus::{GetProcessMemoryInfo, PROCESS_MEMORY_COUNTERS, PROCESS_MEMORY_COUNTERS_EX};
    use windows_sys::Win32::System::Threading::{GetCurrentProcess, GetProcessTimes, GetSystemTimes, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION};

    fn ms(f: &FILETIME) -> f64 {
        (((f.dwHighDateTime as u64) << 32) | f.dwLowDateTime as u64) as f64 / 10_000.0
    }

    pub struct Proc(HANDLE, bool);

    unsafe impl Send for Proc {}

    impl Proc {
        pub fn open(pid: u32) -> Option<Proc> {
            let h = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid) };
            (!h.is_null()).then_some(Proc(h, true))
        }

        pub fn current() -> Proc {
            Proc(unsafe { GetCurrentProcess() }, false)
        }

        pub fn sample(&self) -> Option<Sample> {
            let z = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
            let (mut c, mut e, mut k, mut u) = (z, z, z, z);
            if unsafe { GetProcessTimes(self.0, &mut c, &mut e, &mut k, &mut u) } == 0 {
                return None;
            }
            let mut m: PROCESS_MEMORY_COUNTERS_EX = unsafe { std::mem::zeroed() };
            m.cb = std::mem::size_of::<PROCESS_MEMORY_COUNTERS_EX>() as u32;
            if unsafe { GetProcessMemoryInfo(self.0, &mut m as *mut _ as *mut PROCESS_MEMORY_COUNTERS, m.cb) } == 0 {
                return None;
            }
            Some(Sample { cpu_ms: ms(&k) + ms(&u), working_set: m.WorkingSetSize as u64, private: m.PrivateUsage as u64 })
        }
    }

    impl Drop for Proc {
        fn drop(&mut self) {
            if self.1 {
                unsafe { CloseHandle(self.0) };
            }
        }
    }

    /// The machine's busy CPU time over all cores (kernel + user - idle), in ms.
    pub fn system_busy_ms() -> f64 {
        let z = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
        let (mut i, mut k, mut u) = (z, z, z);
        unsafe { GetSystemTimes(&mut i, &mut k, &mut u) };
        ms(&k) + ms(&u) - ms(&i)
    }
}

#[cfg(not(windows))]
mod imp {
    use super::Sample;
    pub struct Proc;
    impl Proc {
        pub fn open(_pid: u32) -> Option<Proc> {
            None
        }
        pub fn current() -> Proc {
            Proc
        }
        pub fn sample(&self) -> Option<Sample> {
            None
        }
    }
    pub fn system_busy_ms() -> f64 {
        0.0
    }
}

pub use imp::{system_busy_ms, Proc};
