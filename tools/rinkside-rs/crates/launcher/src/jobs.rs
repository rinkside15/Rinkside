//! Background work the UI polls: one job per slot at a time, its result taken
//! once by the next UI tick.

use std::sync::{Arc, Mutex};

pub struct Job<T> {
    inner: Arc<Mutex<Inner<T>>>,
}

struct Inner<T> {
    busy: bool,
    result: Option<T>,
}

impl<T> Default for Job<T> {
    fn default() -> Self {
        Self { inner: Arc::new(Mutex::new(Inner { busy: false, result: None })) }
    }
}

impl<T: Send + 'static> Job<T> {
    /// Starts `work` on a thread unless this job is already running.
    pub fn run(&self, work: impl FnOnce() -> T + Send + 'static) -> bool {
        {
            let mut inner = self.inner.lock().unwrap();
            if inner.busy {
                return false;
            }
            inner.busy = true;
            inner.result = None;
        }
        let slot = Arc::clone(&self.inner);
        std::thread::spawn(move || {
            let result = work();
            let mut inner = slot.lock().unwrap();
            inner.result = Some(result);
            inner.busy = false;
        });
        true
    }

    /// The finished result, once.
    pub fn take(&self) -> Option<T> {
        self.inner.lock().unwrap().result.take()
    }

    pub fn busy(&self) -> bool {
        self.inner.lock().unwrap().busy
    }
}
