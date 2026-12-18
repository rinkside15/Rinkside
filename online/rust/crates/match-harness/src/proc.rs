//! Child processes that never outlive the harness: on Windows every child joins a job object
//! that kills its members when the harness exits (even on a crash); on Linux each child gets
//! SIGKILL when its parent dies (PR_SET_PDEATHSIG).

use std::process::{Child, Command};

#[cfg(windows)]
pub fn spawn(cmd: &mut Command) -> std::io::Result<Child> {
    use std::os::windows::io::AsRawHandle;
    use std::sync::OnceLock;
    use windows_sys::Win32::System::JobObjects::*;

    struct Job(isize);
    // The job handle is only ever used to add processes; Windows handles are thread-safe.
    unsafe impl Send for Job {}
    unsafe impl Sync for Job {}
    static JOB: OnceLock<Job> = OnceLock::new();
    let job = JOB.get_or_init(|| unsafe {
        let h = CreateJobObjectW(std::ptr::null(), std::ptr::null());
        let mut info: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = std::mem::zeroed();
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(h, JobObjectExtendedLimitInformation, &info as *const _ as *const _,
                                std::mem::size_of_val(&info) as u32);
        Job(h as isize)
    });
    let child = cmd.spawn()?;
    unsafe {
        AssignProcessToJobObject(job.0 as _, child.as_raw_handle() as _);
    }
    Ok(child)
}

#[cfg(not(any(windows, target_os = "linux")))]
pub fn spawn(cmd: &mut Command) -> std::io::Result<Child> {
    cmd.spawn()
}

#[cfg(target_os = "linux")]
pub fn spawn(cmd: &mut Command) -> std::io::Result<Child> {
    use std::os::unix::process::CommandExt;
    unsafe {
        cmd.pre_exec(|| {
            libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL);
            Ok(())
        });
    }
    cmd.spawn()
}
