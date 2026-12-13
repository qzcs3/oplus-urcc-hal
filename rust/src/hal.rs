// ColorOS 17 V1 URCC AIDL HAL dispatch (synced with src/Urcc.cpp).
//
// Fixes over OOS15 reference:
//   * Reads the 2nd AIDL parameter (IUrccCallback) in urccResListeningRegister.
//   * Handles ColorOS 17 urccResStateRequest special request.type values
//     (0x0b history, 0x0d PM status, 0x0f power consis, 0x10 dataset, 0x11 feature status).
//   * Returns positive handle >= 1 from urccResCtlRequest (honoring request.handle > 0).
//   * Tracks screen status & power mode from urccRuleCtl (1 / 200).
//   * Restricts property_get/set to safe vendor.urcc.* prefixes.
//   * Thermal sampler reads A52s SM7325 thermal_zone44 (cpuss-0-usr).

use std::collections::HashMap;
use std::ffi::{c_char, c_void, CString};
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use std::sync::Mutex;
use std::thread;
use std::time::Duration;

use urcc_service::core::{fill_state, LeaseEntry, LeaseManager, ResState, UrccCore};
use urcc_service::io_shim as io;

use crate::wire::*;

pub const LOG_TAG: &str = "UrccFramework-halservice";

const CALLBACK_DESCRIPTOR: &str = "vendor.oplus.hardware.urcc.IUrccCallback";

const REQ_TYPE_GET_HISTORY: i32 = 0x0b;
const REQ_TYPE_GET_PM_STATUS: i32 = 0x0d;
const REQ_TYPE_GET_POWER_CONSIS: i32 = 0x0f;
const REQ_TYPE_FETCH_DATASET: i32 = 0x10;
const REQ_TYPE_GET_FEATURE_STATUS: i32 = 0x11;

const RULE_CTRL_SCREEN_STATUS: i32 = 1;
const RULE_CTRL_POWER_MODE: i32 = 200;

const CPU_THERMAL_TEMP: &str = "/sys/class/thermal/thermal_zone44/temp";

pub struct RequestParcel {
    pub req_type: i32,
    pub duration: i64,
    pub handle: i32,
    pub items: Vec<RequestItem>,
}
pub struct RequestItem {
    pub res_id: i32,
    pub _event_id: i32,
    pub res_value: String,
    pub res_path: String,
    pub _desc: String,
}

struct CallbackRef(*mut AIBinder);
unsafe impl Send for CallbackRef {}
unsafe impl Sync for CallbackRef {}

unsafe extern "C" fn cb_noop_create(_args: *mut c_void) -> *mut c_void {
    ptr::null_mut()
}
unsafe extern "C" fn cb_noop_destroy(_user_data: *mut c_void) {}
unsafe extern "C" fn cb_noop_transact(
    _binder: *mut AIBinder,
    _code: TransactionCode,
    _in_parcel: *const AParcel,
    _out_parcel: *mut AParcel,
) -> BinderStatus {
    -31
}

fn define_callback_class() -> *mut AIBinder_Class {
    let descriptor = CString::new(CALLBACK_DESCRIPTOR).unwrap();
    unsafe {
        AIBinder_Class_define(
            descriptor.as_ptr() as *const c_char,
            cb_noop_create,
            cb_noop_destroy,
            cb_noop_transact,
        )
    }
}

impl CallbackRef {
    fn copy(&self) -> CallbackRef {
        if !self.0.is_null() {
            unsafe { AIBinder_incStrong(self.0) };
        }
        CallbackRef(self.0)
    }
}

impl Drop for CallbackRef {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe { AIBinder_decStrong(self.0) };
        }
    }
}

pub struct Service {
    res_callbacks: Mutex<HashMap<i32, CallbackRef>>,
    thermal_callbacks: Mutex<HashMap<i32, CallbackRef>>,
    properties: Mutex<HashMap<String, String>>,
    leases: LeaseManager,
    next_handle: AtomicI32,
    running: AtomicBool,
    callback_class: usize,
    res_sampler: Mutex<Option<thread::JoinHandle<()>>>,
    thermal_sampler: Mutex<Option<thread::JoinHandle<()>>>,
}

impl Service {
    pub fn new() -> Self {
        Service {
            res_callbacks: Mutex::new(HashMap::new()),
            thermal_callbacks: Mutex::new(HashMap::new()),
            properties: Mutex::new(HashMap::new()),
            leases: LeaseManager::new(""),
            next_handle: AtomicI32::new(1),
            running: AtomicBool::new(true),
            callback_class: define_callback_class() as usize,
            res_sampler: Mutex::new(None),
            thermal_sampler: Mutex::new(None),
        }
    }

    fn next_handle(&self) -> i32 {
        let h = self.next_handle.fetch_add(1, Ordering::SeqCst);
        if h <= 0 {
            self.next_handle.store(1, Ordering::SeqCst);
            self.next_handle.fetch_add(1, Ordering::SeqCst)
        } else {
            h
        }
    }

    fn associate_callback(&self, callback: *mut AIBinder) -> bool {
        if callback.is_null() {
            return false;
        }
        let class = self.callback_class as *const AIBinder_Class;
        if class.is_null() {
            return false;
        }
        let ok = unsafe { AIBinder_associateClass(callback, class) };
        if !ok {
            log(LOG_LEVEL_ERROR, LOG_TAG, "associateClass failed for callback binder");
        }
        ok
    }

    fn ensure_res_sampler(&self) {
        let mut slot = self.res_sampler.lock().unwrap_or_else(|p| p.into_inner());
        if slot.is_none() {
            let state = self as *const Service as usize;
            *slot = Some(
                thread::Builder::new()
                    .name("UrccResSampler".into())
                    .spawn(move || res_sampler_loop(state))
                    .expect("res sampler thread"),
            );
        }
    }

    fn ensure_thermal_sampler(&self) {
        let mut slot = self.thermal_sampler.lock().unwrap_or_else(|p| p.into_inner());
        if slot.is_none() {
            let state = self as *const Service as usize;
            *slot = Some(
                thread::Builder::new()
                    .name("UrccThermalSampler".into())
                    .spawn(move || thermal_sampler_loop(state))
                    .expect("thermal sampler thread"),
            );
        }
    }
}

const RES_GPU_BUSY: u32 = 0x0102_0220;
const RES_CPU_LOAD_SILVER: u32 = 0x0101_08a0;
const RES_CPU_LOAD_GOLD: u32 = 0x0101_08b0;
const RES_CPU_LOAD_PRIME: u32 = 0x0101_08c0;

fn sample_once() -> Vec<ResState> {
    vec![
        fill_state(RES_GPU_BUSY),
        fill_state(RES_CPU_LOAD_SILVER),
        fill_state(RES_CPU_LOAD_GOLD),
        fill_state(RES_CPU_LOAD_PRIME),
    ]
}

fn res_sampler_loop(state: usize) {
    let svc = unsafe { &*(state as *const Service) };
    let interval = Duration::from_millis(500);
    while svc.running.load(Ordering::Relaxed) {
        thread::sleep(interval);
        if !svc.running.load(Ordering::Relaxed) {
            break;
        }
        {
            let callbacks = svc.res_callbacks.lock().unwrap_or_else(|p| p.into_inner());
            if callbacks.is_empty() {
                continue;
            }
        }
        let sample = sample_once();
        let snapshot: Vec<(i32, CallbackRef)> = {
            let callbacks = svc.res_callbacks.lock().unwrap_or_else(|p| p.into_inner());
            callbacks.iter().map(|(k, v)| (*k, v.copy())).collect()
        };
        let mut dead = Vec::new();
        for (handle, callback) in &snapshot {
            if !push_callback_event(callback.0, &sample) {
                dead.push(*handle);
            }
        }
        drop(snapshot);
        if !dead.is_empty() {
            let mut callbacks = svc.res_callbacks.lock().unwrap_or_else(|p| p.into_inner());
            for handle in dead {
                let _ = callbacks.remove(&handle);
            }
        }
    }
}

fn thermal_sampler_loop(state: usize) {
    let svc = unsafe { &*(state as *const Service) };
    let ids = [0x0105_1fe0u32, 0x0105_1ff0, 0x0105_1fd0, 0x0105_0030, 0x0105_0050, 0x0105_0040];
    let mut last_temp: Option<i64> = None;
    let interval = Duration::from_secs(1);
    while svc.running.load(Ordering::Relaxed) {
        thread::sleep(interval);
        if !svc.running.load(Ordering::Relaxed) {
            break;
        }
        {
            let callbacks = svc.thermal_callbacks.lock().unwrap_or_else(|p| p.into_inner());
            if callbacks.is_empty() {
                continue;
            }
        }
        let temp = io::read_int(CPU_THERMAL_TEMP);
        match (temp, last_temp) {
            (Some(t), Some(prev)) if (t - prev).abs() < 1000 => continue,
            (Some(t), _) => last_temp = Some(t),
            (None, _) => continue,
        }
        let sample: Vec<ResState> = ids.iter().map(|id| fill_state(*id)).collect();
        let snapshot: Vec<(i32, CallbackRef)> = {
            let callbacks = svc.thermal_callbacks.lock().unwrap_or_else(|p| p.into_inner());
            callbacks.iter().map(|(k, v)| (*k, v.copy())).collect()
        };
        let mut dead = Vec::new();
        for (handle, callback) in &snapshot {
            if !push_callback_event(callback.0, &sample) {
                dead.push(*handle);
            }
        }
        drop(snapshot);
        if !dead.is_empty() {
            let mut callbacks = svc.thermal_callbacks.lock().unwrap_or_else(|p| p.into_inner());
            for handle in dead {
                let _ = callbacks.remove(&handle);
            }
        }
    }
}

pub unsafe extern "C" fn on_create(_args: *mut c_void) -> *mut c_void {
    Box::into_raw(Box::new(Service::new())) as *mut c_void
}

pub unsafe extern "C" fn on_destroy(user_data: *mut c_void) {
    if user_data.is_null() {
        return;
    }
    let raw = user_data as *mut Service;
    (*raw).running.store(false, Ordering::Relaxed);
    if let Some(handle) = (*raw).res_sampler.lock().unwrap_or_else(|p| p.into_inner()).take() {
        let _ = handle.join();
    }
    if let Some(handle) = (*raw).thermal_sampler.lock().unwrap_or_else(|p| p.into_inner()).take() {
        let _ = handle.join();
    }
    drop(Box::from_raw(raw));
}

pub unsafe extern "C" fn on_transact(
    binder: *mut AIBinder,
    code: TransactionCode,
    in_parcel: *const AParcel,
    out_parcel: *mut AParcel,
) -> BinderStatus {
    log(LOG_LEVEL_INFO, LOG_TAG, &format!("onTransact code={} size={}", code, data_size(in_parcel)));
    let svc: &Service = match AIBinder_getUserData(binder) {
        p if !p.is_null() => &*(p as *const Service),
        _ => return -31,
    };
    let result: Result<(), BinderStatus> = match code {
        1 => dispatch_init(out_parcel),
        2 => dispatch_res_ctl_request(svc, in_parcel, out_parcel),
        3 => dispatch_res_ctl_release(svc, in_parcel, out_parcel),
        4 => dispatch_res_state_request(in_parcel, out_parcel),
        5 => dispatch_res_listening_register(svc, in_parcel, out_parcel),
        6 => dispatch_res_listening_unregister(svc, in_parcel, out_parcel),
        7 => dispatch_property_get(svc, in_parcel, out_parcel),
        8 => dispatch_property_set(svc, in_parcel, out_parcel),
        9 => dispatch_thermal_listening_register(svc, in_parcel, out_parcel),
        10 => dispatch_thermal_listening_unregister(svc, in_parcel, out_parcel),
        11 => dispatch_uah_notify_ext(in_parcel, out_parcel),
        12 => dispatch_set_related_sys_info(in_parcel, out_parcel),
        13 => dispatch_rule_ctl(in_parcel, out_parcel),
        14 => dispatch_res_ctl_request_bypass(svc, in_parcel),
        TRANSACTION_GET_INTERFACE_VERSION => {
            write_ok_status(out_parcel).and_then(|()| write_i32(out_parcel, 1))
        }
        TRANSACTION_GET_INTERFACE_HASH => {
            write_ok_status(out_parcel)
                .and_then(|()| write_string(out_parcel, "cae43655eaf0af39cbb6d273c5e2206eebe33a10"))
        }
        _ => return -31,
    };
    match result {
        Ok(()) => STATUS_OK,
        Err(rc) => rc,
    }
}

type DispatchResult = Result<(), BinderStatus>;

fn dispatch_init(out: *mut AParcel) -> DispatchResult {
    log(LOG_LEVEL_INFO, LOG_TAG, "Urcc::init is called");
    write_ok_status(out)
}

fn read_request_parcel(in_parcel: *const AParcel) -> Result<RequestParcel, BinderStatus> {
    let (parcel, callback) = read_request_parcel_inner(in_parcel)?;
    if !callback.is_null() {
        unsafe { AIBinder_decStrong(callback) };
    }
    Ok(parcel)
}

fn read_request_parcel_inner(in_parcel: *const AParcel) -> Result<(RequestParcel, *mut AIBinder), BinderStatus> {
    let (p_start, p_size) = read_parcelable_header(in_parcel)?;
    let req_type = read_i32(in_parcel)?;
    let raw_len = read_i32(in_parcel)?;
    if raw_len > MAX_PARCEL_ARRAY_LEN {
        return Err(-22); // STATUS_BAD_VALUE
    }
    let len = raw_len.max(0);
    let mut items = Vec::with_capacity(len as usize);
    for _ in 0..len {
        let (i_start, i_size) = read_parcelable_header(in_parcel)?;
        let res_id = read_i32(in_parcel)?;
        let _event_id = read_i32(in_parcel)?;
        let res_value = read_string(in_parcel)?.unwrap_or_default();
        let res_path = read_string(in_parcel)?.unwrap_or_default();
        let _desc = read_string(in_parcel)?.unwrap_or_default();
        finish_parcelable(in_parcel, i_start, i_size)?;
        items.push(RequestItem { res_id, _event_id, res_value, res_path, _desc });
    }
    let _screenoff_support = read_bool(in_parcel)?;
    let _prio = read_i32(in_parcel)?;
    let _calling_pid = read_i32(in_parcel)?;
    let _calling_uid = read_i32(in_parcel)?;
    let duration = read_i64(in_parcel)?;
    let _params = read_string_array(in_parcel)?;
    let handle = read_i32(in_parcel)?;
    let callback = read_strong_binder(in_parcel)?;
    let _pkg_name = read_string(in_parcel)?;
    let _identity = read_string(in_parcel)?;
    let _other_data = read_byte_array(in_parcel)?;
    finish_parcelable(in_parcel, p_start, p_size)?;
    Ok((RequestParcel { req_type, duration, handle, items }, callback))
}

fn apply_request(items: &[RequestItem], mut out_leases: Option<&mut Vec<LeaseEntry>>) -> usize {
    let mut applied = 0usize;
    for item in items {
        log(
            LOG_LEVEL_INFO,
            LOG_TAG,
            &format!("urcc ctl: id=0x{:x} path={} value={}", item.res_id, item.res_path, item.res_value),
        );
        if item.res_value.is_empty() {
            continue;
        }
        let mut lease: Option<LeaseEntry> = None;
        let lease_arg = if out_leases.is_some() {
            Some(&mut lease)
        } else {
            None
        };
        let ok = if item.res_path.starts_with('/') {
            UrccCore::write_node_with_lease(&item.res_path, &item.res_value, lease_arg).is_ok()
        } else {
            UrccCore::apply_with_lease(item.res_id as u32, &item.res_value, lease_arg).is_ok()
        };
        if ok {
            applied += 1;
            if let (Some(list), Some(entry)) = (out_leases.as_deref_mut(), lease) {
                list.push(entry);
            }
        }
    }
    applied
}

fn dispatch_res_ctl_request(svc: &Service, in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let request = read_request_parcel(in_parcel)?;
    let handle = if request.handle > 0 { request.handle } else { svc.next_handle() };
    let mut leases = Vec::new();
    apply_request(&request.items, Some(&mut leases));
    if !leases.is_empty() || request.handle > 0 {
        let duration = if request.duration == 0x7fff_ffff { 0 } else { request.duration };
        svc.leases.record_lease(handle, leases, duration);
    }
    write_ok_status(out)?;
    write_i32(out, handle)
}

fn dispatch_res_ctl_release(svc: &Service, in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let handle = read_i32(in_parcel)?;
    // Donor liburcccore.so::urccResCtlRelease only releases resource leases, never callbacks.
    svc.leases.release_lease(handle);
    write_ok_status(out)?;
    write_i32(out, 0)
}

fn write_state_vec(out: *mut AParcel, results: &[ResState]) -> DispatchResult {
    write_ok_status(out)?;
    write_parcelable_array(out, results, |item| {
        let start = begin_parcelable(out)?;
        write_i32(out, item.res_id)?;
        write_i32(out, item.event_id)?;
        write_string(out, &item.res_value)?;
        write_string(out, &item.res_path)?;
        write_string(out, &item.desc)?;
        end_parcelable(out, start)
    })
}

fn dispatch_res_state_request(in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let request = read_request_parcel(in_parcel)?;
    if request.req_type == REQ_TYPE_GET_FEATURE_STATUS {
        let results: Vec<ResState> = if request.items.is_empty() {
            vec![ResState {
                res_id: 0,
                event_id: 0,
                res_value: "0".to_string(),
                res_path: "0".to_string(),
                desc: "feature_status".to_string(),
            }]
        } else {
            request
                .items
                .iter()
                .map(|it| ResState {
                    res_id: it.res_id,
                    event_id: 0,
                    res_value: "0".to_string(),
                    res_path: "0".to_string(),
                    desc: "feature_status".to_string(),
                })
                .collect()
        };
        return write_state_vec(out, &results);
    }
    if request.req_type == REQ_TYPE_GET_PM_STATUS {
        let queried = request.items.first().map(|i| i.res_id).unwrap_or(0);
        let active = UrccCore::power_mode();
        let results = vec![ResState {
            res_id: queried,
            event_id: 0,
            res_value: if queried == active { "1" } else { "0" }.to_string(),
            res_path: "0".to_string(),
            desc: "power_mode".to_string(),
        }];
        return write_state_vec(out, &results);
    }
    if request.req_type == REQ_TYPE_GET_POWER_CONSIS {
        let results = vec![ResState {
            res_id: 0x0101_1670,
            event_id: 0,
            res_value: "0".to_string(),
            res_path: "0".to_string(),
            desc: "power_consis".to_string(),
        }];
        return write_state_vec(out, &results);
    }
    if request.req_type == REQ_TYPE_FETCH_DATASET {
        // Donor urccResStateRequest returns the reported-data ring buffer for
        // Uah_fetch_dataset (0x10). An empty vector triggers
        // "E/[UAH_CLIENT]: failed to get resource value" in the client, so
        // return a live telemetry snapshot.
        return write_state_vec(out, &sample_once());
    }
    if request.req_type == REQ_TYPE_GET_HISTORY {
        return write_state_vec(out, &[]);
    }

    let mut results: Vec<ResState> = Vec::new();
    for item in &request.items {
        if item.res_path.starts_with('/') {
            let raw = UrccCore::read_node(&item.res_path);
            let val = if raw.is_empty() { "-1".to_string() } else { raw };
            results.push(ResState {
                res_id: item.res_id,
                event_id: 0,
                res_value: val,
                res_path: "0".to_string(),
                desc: item.res_path.clone(),
            });
        } else {
            results.push(fill_state(item.res_id as u32));
        }
    }
    if results.is_empty() {
        results = sample_once();
    }
    write_state_vec(out, &results)
}

fn dispatch_res_listening_register(svc: &Service, in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let (_parcel, parcel_cb) = read_request_parcel_inner(in_parcel)?;
    // ColorOS 17 wire contract: 2nd AIDL argument is IUrccCallback.
    let arg_cb = read_strong_binder(in_parcel)?;
    let effective = if !arg_cb.is_null() {
        if !parcel_cb.is_null() {
            unsafe { AIBinder_decStrong(parcel_cb) };
        }
        arg_cb
    } else {
        parcel_cb
    };
    if !svc.associate_callback(effective) {
        if !effective.is_null() {
            unsafe { AIBinder_decStrong(effective) };
        }
        write_ok_status(out)?;
        return write_i32(out, -1);
    }
    let handle = svc.next_handle();
    svc.res_callbacks
        .lock()
        .unwrap_or_else(|p| p.into_inner())
        .insert(handle, CallbackRef(effective));
    svc.ensure_res_sampler();
    write_ok_status(out)?;
    write_i32(out, handle)
}

fn dispatch_res_listening_unregister(svc: &Service, in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let handle = read_i32(in_parcel)?;
    let removed = { svc.res_callbacks.lock().unwrap_or_else(|p| p.into_inner()).remove(&handle) };
    drop(removed);
    write_ok_status(out)?;
    write_i32(out, 0)
}

fn is_allowed_vendor_prop(key: &str) -> bool {
    const PREFIXES: &[&str] = &[
        "vendor.urcc.",
        "vendor.oplus.urcc.",
        "persist.vendor.urcc.",
        "persist.vendor.oplus.urcc.",
        "ro.vendor.oplus.urcc.",
    ];
    PREFIXES.iter().any(|p| key.len() > p.len() && key.starts_with(p))
}

fn dispatch_property_get(svc: &Service, in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let key = read_string(in_parcel)?.unwrap_or_default();
    let value = if is_allowed_vendor_prop(&key) {
        io::property_get(&key)
            .or_else(|| svc.properties.lock().unwrap_or_else(|p| p.into_inner()).get(&key).cloned())
            .unwrap_or_default()
    } else {
        svc.properties
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .get(&key)
            .cloned()
            .unwrap_or_default()
    };
    write_ok_status(out)?;
    write_string(out, &value)
}

fn dispatch_property_set(svc: &Service, in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let key = read_string(in_parcel)?.unwrap_or_default();
    let value = read_string(in_parcel)?.unwrap_or_default();
    if key.is_empty() || key.len() > 96 || value.len() > 92 {
        write_ok_status(out)?;
        return write_i32(out, -1);
    }
    {
        let mut props = svc.properties.lock().unwrap_or_else(|p| p.into_inner());
        if props.len() >= 128 && !props.contains_key(&key) {
            if let Some(first) = props.keys().next().cloned() {
                props.remove(&first);
            }
        }
        props.insert(key.clone(), value.clone());
    }
    if is_allowed_vendor_prop(&key) {
        let _ = io::property_set(&key, &value);
    }
    write_ok_status(out)?;
    write_i32(out, 0)
}

fn dispatch_thermal_listening_register(svc: &Service, in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let _types = read_int32_array(in_parcel)?;
    let callback = read_strong_binder(in_parcel)?;
    if !svc.associate_callback(callback) {
        if !callback.is_null() {
            unsafe { AIBinder_decStrong(callback) };
        }
        write_ok_status(out)?;
        return write_i32(out, -1);
    }
    let handle = svc.next_handle();
    svc.thermal_callbacks
        .lock()
        .unwrap_or_else(|p| p.into_inner())
        .insert(handle, CallbackRef(callback));
    svc.ensure_thermal_sampler();
    write_ok_status(out)?;
    write_i32(out, handle)
}

fn dispatch_thermal_listening_unregister(svc: &Service, in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let handle = read_i32(in_parcel)?;
    let removed = {
        svc.thermal_callbacks
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .remove(&handle)
    };
    drop(removed);
    write_ok_status(out)?;
    write_i32(out, 0)
}

fn dispatch_uah_notify_ext(in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    // Verified in donor vendor.oplus.hardware.urcc-service: pure no-op returning 0.
    let _src = read_i32(in_parcel)?;
    let _typ = read_i32(in_parcel)?;
    let _data = read_int32_array(in_parcel)?;
    write_ok_status(out)?;
    write_i32(out, 0)
}

fn dispatch_set_related_sys_info(in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let _type = read_i32(in_parcel)?;
    let _info = read_byte_array(in_parcel)?;
    write_ok_status(out)?;
    write_i32(out, 0)
}

fn dispatch_rule_ctl(in_parcel: *const AParcel, out: *mut AParcel) -> DispatchResult {
    let typ = read_i32(in_parcel)?;
    let rule = read_i32(in_parcel)?;
    let raw_len = read_i32(in_parcel)?;
    if raw_len > MAX_PARCEL_ARRAY_LEN {
        return Err(-22); // STATUS_BAD_VALUE
    }
    let len = raw_len.max(0);
    let mut items = Vec::with_capacity(len as usize);
    for _ in 0..len {
        let (i_start, i_size) = read_parcelable_header(in_parcel)?;
        let res_id = read_i32(in_parcel)?;
        let _event_id = read_i32(in_parcel)?;
        let res_value = read_string(in_parcel)?.unwrap_or_default();
        let res_path = read_string(in_parcel)?.unwrap_or_default();
        let _desc = read_string(in_parcel)?.unwrap_or_default();
        finish_parcelable(in_parcel, i_start, i_size)?;
        items.push(RequestItem { res_id, _event_id, res_value, res_path, _desc });
    }
    if typ == RULE_CTRL_SCREEN_STATUS {
        UrccCore::set_screen_off(rule == 0);
    } else if typ == RULE_CTRL_POWER_MODE {
        UrccCore::set_power_mode(rule);
    }
    apply_request(&items, None);
    write_ok_status(out)?;
    write_i32(out, 0)
}

/// Oneway transaction (txn 14): no reply parcel written.
fn dispatch_res_ctl_request_bypass(svc: &Service, in_parcel: *const AParcel) -> DispatchResult {
    let request = read_request_parcel(in_parcel)?;
    let mut leases = Vec::new();
    apply_request(&request.items, Some(&mut leases));
    if !leases.is_empty() || request.handle > 0 {
        let handle = if request.handle > 0 { request.handle } else { svc.next_handle() };
        let mut duration = if request.duration == 0x7fff_ffff { 0 } else { request.duration };
        if request.handle <= 0 && duration <= 0 {
            duration = 5000;
        }
        svc.leases.record_lease(handle, leases, duration);
    }
    Ok(())
}
