// OPlus URCC AIDL V1 HAL service entry point (Samsung Galaxy A52s 5G / SM7325).

#[path = "../wire.rs"]
mod wire;
#[path = "../hal.rs"]
mod hal;

use std::ffi::CString;
use std::os::raw::{c_char, c_int};

use hal::{on_create, on_destroy, on_transact, LOG_TAG};
use wire::{
    log, AIBinder_Class_define, AIBinder_markVintfStability, AIBinder_new,
    AServiceManager_addService, ABinderProcess_joinThreadPool,
    ABinderProcess_setThreadPoolMaxThreadCount, ABinderProcess_startThreadPool,
    LOG_LEVEL_ERROR, LOG_LEVEL_INFO,
};

const DESCRIPTOR: &str = "vendor.oplus.hardware.urcc.IUrcc";
const INSTANCE: &str = "vendor.oplus.hardware.urcc.IUrcc/default";
const THREAD_NAME: &str = "UrccMainThread";

const SCHED_FIFO: c_int = 1;
#[repr(C)]
struct SchedParam {
    sched_priority: c_int,
}
const PR_SET_NAME: c_int = 15;

extern "C" {
    fn prctl(option: c_int, arg2: usize, arg3: usize, arg4: usize, arg5: usize) -> c_int;
    fn sched_setscheduler(pid: c_int, policy: c_int, param: *const SchedParam) -> c_int;
}

fn main() {
    unsafe {
        ABinderProcess_setThreadPoolMaxThreadCount(4);
        ABinderProcess_startThreadPool();
    }

    let descriptor = CString::new(DESCRIPTOR).unwrap();
    let class = unsafe {
        AIBinder_Class_define(
            descriptor.as_ptr() as *const c_char,
            on_create,
            on_destroy,
            on_transact,
        )
    };
    if class.is_null() {
        log(LOG_LEVEL_ERROR, LOG_TAG, "AIBinder_Class_define failed");
        std::process::exit(1);
    }

    let binder = unsafe { AIBinder_new(class, std::ptr::null_mut()) };
    if binder.is_null() {
        log(LOG_LEVEL_ERROR, LOG_TAG, "AIBinder_new failed");
        std::process::exit(1);
    }
    // Mandatory for @VintfStability Treble binder transactions.
    unsafe { AIBinder_markVintfStability(binder) };

    let instance = CString::new(INSTANCE).unwrap();
    let status = unsafe { AServiceManager_addService(binder, instance.as_ptr() as *const c_char) };
    if status != 0 {
        log(
            LOG_LEVEL_ERROR,
            LOG_TAG,
            &format!("start urcc hal service failed status:{}", status),
        );
        std::process::exit(1);
    }

    let param = SchedParam { sched_priority: 1 };
    let rc = unsafe { sched_setscheduler(0, SCHED_FIFO, &param) };
    if rc != 0 {
        log(LOG_LEVEL_INFO, LOG_TAG, "SCHED_FIFO not applied; continuing with default scheduler");
    }
    let name = CString::new(THREAD_NAME).unwrap();
    unsafe { prctl(PR_SET_NAME, name.as_ptr() as usize, 0, 0, 0) };

    log(LOG_LEVEL_INFO, LOG_TAG, "Urcc HAL AIDL Service is started.");

    unsafe { ABinderProcess_joinThreadPool() };

    log(LOG_LEVEL_ERROR, LOG_TAG, "Urcc HAL AIDL Service exited.");
    std::process::exit(1);
}
