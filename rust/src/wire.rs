// Raw FFI to libbinder_ndk (the stable C API) and parcel helpers.
//
// ColorOS 17 V1 contract verified against donor vendor.oplus.hardware.urcc-V1-ndk.so:
//   - Interface: vendor.oplus.hardware.urcc.IUrcc (V1, hash cae43655eaf0af39cbb6d273c5e2206eebe33a10)
//   - Stability: @VintfStability (AIBinder_markVintfStability)
//   - Callback:  oneway IUrccCallback::onCallback (FLAG_ONEWAY | FLAG_PRIVATE_LOCAL = 0x10000001)
//   - Bypass:    oneway uahResCtlRequestBypass (txn 14)

#![allow(dead_code)]

use std::ffi::{c_char, c_void, CString};
use std::os::raw::c_int;
use std::ptr;

#[repr(C)]
pub struct AIBinder {
    _private: [u8; 0],
}
#[repr(C)]
pub struct AIBinder_Class {
    _private: [u8; 0],
}
#[repr(C)]
pub struct AParcel {
    _private: [u8; 0],
}
#[repr(C)]
pub struct AStatus {
    _private: [u8; 0],
}

pub type BinderStatus = c_int;
pub type TransactionCode = u32;

pub const STATUS_OK: BinderStatus = 0;

pub const FIRST_CALL_TRANSACTION: TransactionCode = 1;
pub const TRANSACTION_GET_INTERFACE_VERSION: TransactionCode = 16777215;
pub const TRANSACTION_GET_INTERFACE_HASH: TransactionCode = 16777214;

pub const FLAG_ONEWAY: u32 = 0x1;
pub const FLAG_PRIVATE_LOCAL: u32 = 0x1000_0000;

pub const LOG_LEVEL_INFO: c_int = 4;
pub const LOG_LEVEL_ERROR: c_int = 6;

pub const PROP_VALUE_MAX: usize = 92;

pub type OnCreate = unsafe extern "C" fn(args: *mut c_void) -> *mut c_void;
pub type OnDestroy = unsafe extern "C" fn(user_data: *mut c_void);
pub type OnTransact = unsafe extern "C" fn(
    binder: *mut AIBinder,
    code: TransactionCode,
    in_parcel: *const AParcel,
    out_parcel: *mut AParcel,
) -> BinderStatus;

extern "C" {
    pub fn AIBinder_Class_define(
        interface_descriptor: *const c_char,
        on_create: OnCreate,
        on_destroy: OnDestroy,
        on_transact: OnTransact,
    ) -> *mut AIBinder_Class;
    pub fn AIBinder_new(class: *mut AIBinder_Class, args: *mut c_void) -> *mut AIBinder;
    pub fn AIBinder_markVintfStability(binder: *mut AIBinder);
    pub fn AIBinder_associateClass(binder: *mut AIBinder, clazz: *const AIBinder_Class) -> bool;
    pub fn AIBinder_getUserData(binder: *mut AIBinder) -> *mut c_void;
    pub fn AIBinder_prepareTransaction(binder: *mut AIBinder, in_parcel: *mut *mut AParcel) -> BinderStatus;
    pub fn AIBinder_transact(
        binder: *mut AIBinder,
        code: TransactionCode,
        in_parcel: *mut *mut AParcel,
        out_parcel: *mut *mut AParcel,
        flags: u32,
    ) -> BinderStatus;
    pub fn AIBinder_incStrong(binder: *mut AIBinder);
    pub fn AIBinder_decStrong(binder: *mut AIBinder);

    pub fn AServiceManager_addService(binder: *mut AIBinder, instance: *const c_char) -> BinderStatus;

    pub fn ABinderProcess_setThreadPoolMaxThreadCount(num_threads: u32) -> bool;
    pub fn ABinderProcess_startThreadPool();
    pub fn ABinderProcess_joinThreadPool();

    pub fn AParcel_delete(parcel: *mut AParcel);
    pub fn AParcel_writeInt32(parcel: *mut AParcel, value: i32) -> BinderStatus;
    pub fn AParcel_readInt32(parcel: *const AParcel, value: *mut i32) -> BinderStatus;
    pub fn AParcel_writeBool(parcel: *mut AParcel, value: bool) -> BinderStatus;
    pub fn AParcel_readBool(parcel: *const AParcel, value: *mut bool) -> BinderStatus;
    pub fn AParcel_writeInt64(parcel: *mut AParcel, value: i64) -> BinderStatus;
    pub fn AParcel_readInt64(parcel: *const AParcel, value: *mut i64) -> BinderStatus;
    pub fn AParcel_writeString(parcel: *mut AParcel, string: *const c_char, length: i32) -> BinderStatus;
    pub fn AParcel_readString(
        parcel: *const AParcel,
        string_data: *mut c_void,
        allocator: Option<unsafe extern "C" fn(*mut c_void, i32, *mut *mut c_char) -> bool>,
    ) -> BinderStatus;
    pub fn AParcel_readByteArray(
        parcel: *const AParcel,
        array_data: *mut c_void,
        allocator: Option<unsafe extern "C" fn(*mut c_void, i32, *mut *mut i8) -> bool>,
    ) -> BinderStatus;
    pub fn AParcel_writeByteArray(parcel: *mut AParcel, array_data: *const i8, length: i32) -> BinderStatus;
    pub fn AParcel_readInt32Array(
        parcel: *const AParcel,
        array_data: *mut c_void,
        allocator: Option<unsafe extern "C" fn(*mut c_void, i32, *mut *mut i32) -> bool>,
    ) -> BinderStatus;
    pub fn AParcel_writeStrongBinder(parcel: *mut AParcel, binder: *mut AIBinder) -> BinderStatus;
    pub fn AParcel_readStrongBinder(parcel: *const AParcel, binder: *mut *mut AIBinder) -> BinderStatus;
    pub fn AParcel_writeStatusHeader(parcel: *mut AParcel, status: *const AStatus) -> BinderStatus;
    pub fn AParcel_readStatusHeader(parcel: *const AParcel, status: *mut *mut AStatus) -> BinderStatus;
    pub fn AParcel_getDataPosition(parcel: *const AParcel) -> i32;
    pub fn AParcel_setDataPosition(parcel: *const AParcel, position: i32) -> BinderStatus;
    pub fn AParcel_getDataSize(parcel: *const AParcel) -> i32;

    pub fn AStatus_newOk() -> *mut AStatus;
    pub fn AStatus_delete(status: *mut AStatus);
    pub fn AStatus_isOk(status: *const AStatus) -> bool;

    pub fn __android_log_print(prio: c_int, tag: *const c_char, fmt: *const c_char, ...) -> c_int;
    fn __system_property_get(name: *const c_char, value: *mut c_char) -> c_int;
}

/// Strictly Treble-compliant verbose-logging gate (vendor-scoped props only).
pub fn debug_enabled() -> bool {
    fn read(key: &str) -> Option<String> {
        let key = CString::new(key).ok()?;
        let mut buf = vec![0u8; PROP_VALUE_MAX];
        let n = unsafe { __system_property_get(key.as_ptr(), buf.as_mut_ptr() as *mut c_char) };
        if n <= 0 {
            return None;
        }
        buf.truncate(n as usize);
        String::from_utf8(buf).ok()
    }

    if let Some(value) = read("persist.vendor.oplus.urcc.debug") {
        return value == "1" || value == "true";
    }
    read("persist.vendor.rianixia.debug")
        .map(|value| value == "1" || value == "true")
        .unwrap_or(false)
}

pub fn log(level: c_int, tag: &str, msg: &str) {
    if level <= LOG_LEVEL_INFO && !debug_enabled() {
        return;
    }
    let tag = match CString::new(tag) {
        Ok(t) => t,
        Err(_) => return,
    };
    let fmt = CString::new("%s").unwrap();
    let msg = match CString::new(msg) {
        Ok(m) => m,
        Err(_) => return,
    };
    unsafe {
        __android_log_print(level, tag.as_ptr(), fmt.as_ptr(), msg.as_ptr());
    }
}

pub fn get_pos(parcel: *const AParcel) -> i32 {
    unsafe { AParcel_getDataPosition(parcel) }
}

pub fn set_pos(parcel: *const AParcel, pos: i32) -> Result<(), BinderStatus> {
    let rc = unsafe { AParcel_setDataPosition(parcel, pos) };
    if rc == STATUS_OK { Ok(()) } else { Err(rc) }
}

pub fn begin_parcelable(out: *mut AParcel) -> Result<i32, BinderStatus> {
    write_i32(out, 1)?;
    let start = get_pos(out);
    write_i32(out, 0)?;
    Ok(start)
}

pub fn end_parcelable(out: *mut AParcel, start: i32) -> Result<(), BinderStatus> {
    let end = get_pos(out);
    set_pos(out, start)?;
    write_i32(out, end - start)?;
    set_pos(out, end)
}

pub fn read_parcelable_header(in_parcel: *const AParcel) -> Result<(i32, i32), BinderStatus> {
    let marker = read_i32(in_parcel)?;
    if marker == 0 {
        return Err(-29); // STATUS_UNEXPECTED_NULL
    }
    let start = get_pos(in_parcel);
    let size = read_i32(in_parcel)?;
    if size < 4 {
        return Err(-22); // STATUS_BAD_VALUE
    }
    Ok((start, size))
}

pub fn finish_parcelable(in_parcel: *const AParcel, start: i32, size: i32) -> Result<(), BinderStatus> {
    set_pos(in_parcel, start + size)
}

pub fn write_ok_status(out: *mut AParcel) -> Result<(), BinderStatus> {
    let status = unsafe { AStatus_newOk() };
    if status.is_null() {
        return Err(STATUS_OK - 1);
    }
    let rc = unsafe { AParcel_writeStatusHeader(out, status) };
    unsafe { AStatus_delete(status) };
    if rc == STATUS_OK { Ok(()) } else { Err(rc) }
}

pub fn write_i32(out: *mut AParcel, value: i32) -> Result<(), BinderStatus> {
    let rc = unsafe { AParcel_writeInt32(out, value) };
    if rc == STATUS_OK { Ok(()) } else { Err(rc) }
}

pub fn write_i64(out: *mut AParcel, value: i64) -> Result<(), BinderStatus> {
    let rc = unsafe { AParcel_writeInt64(out, value) };
    if rc == STATUS_OK { Ok(()) } else { Err(rc) }
}

pub fn write_bool(out: *mut AParcel, value: bool) -> Result<(), BinderStatus> {
    let rc = unsafe { AParcel_writeBool(out, value) };
    if rc == STATUS_OK { Ok(()) } else { Err(rc) }
}

pub fn write_byte_array(out: *mut AParcel, values: &[u8]) -> Result<(), BinderStatus> {
    let rc = unsafe { AParcel_writeByteArray(out, values.as_ptr() as *const i8, values.len() as i32) };
    if rc == STATUS_OK { Ok(()) } else { Err(rc) }
}

pub fn write_string(out: *mut AParcel, value: &str) -> Result<(), BinderStatus> {
    let cstr = match CString::new(value) {
        Ok(c) => c,
        Err(_) => return Err(STATUS_OK - 2),
    };
    let rc = unsafe { AParcel_writeString(out, cstr.as_ptr(), cstr.as_bytes().len() as i32) };
    if rc == STATUS_OK { Ok(()) } else { Err(rc) }
}

pub fn write_parcelable_array<F>(
    out: *mut AParcel,
    items: &[urcc_service::core::ResState],
    mut element: F,
) -> Result<(), BinderStatus>
where
    F: FnMut(&urcc_service::core::ResState) -> Result<(), BinderStatus>,
{
    write_i32(out, items.len() as i32)?;
    for item in items {
        element(item)?;
    }
    Ok(())
}

pub fn read_i32(in_parcel: *const AParcel) -> Result<i32, BinderStatus> {
    let mut value: i32 = 0;
    let rc = unsafe { AParcel_readInt32(in_parcel, &mut value) };
    if rc == STATUS_OK { Ok(value) } else { Err(rc) }
}

pub fn read_i64(in_parcel: *const AParcel) -> Result<i64, BinderStatus> {
    let mut value: i64 = 0;
    let rc = unsafe { AParcel_readInt64(in_parcel, &mut value) };
    if rc == STATUS_OK { Ok(value) } else { Err(rc) }
}

pub fn read_bool(in_parcel: *const AParcel) -> Result<bool, BinderStatus> {
    let mut value: bool = false;
    let rc = unsafe { AParcel_readBool(in_parcel, &mut value) };
    if rc == STATUS_OK { Ok(value) } else { Err(rc) }
}

struct StringCtx {
    buf: *mut u8,
    len: i32,
}

impl Drop for StringCtx {
    fn drop(&mut self) {
        if !self.buf.is_null() {
            unsafe {
                let layout = std::alloc::Layout::array::<u8>(self.len.max(0) as usize).unwrap_unchecked();
                std::alloc::dealloc(self.buf, layout);
            }
        }
    }
}

unsafe extern "C" fn string_allocator(ctx: *mut c_void, len: i32, out_buffer: *mut *mut c_char) -> bool {
    let ctx = &mut *(ctx as *mut StringCtx);
    if len <= 0 {
        ctx.len = len;
        ctx.buf = ptr::null_mut();
        return true;
    }
    let layout = match std::alloc::Layout::array::<u8>(len as usize) {
        Ok(l) => l,
        Err(_) => return false,
    };
    let p = std::alloc::alloc(layout);
    if p.is_null() {
        return false;
    }
    ctx.buf = p;
    ctx.len = len;
    *out_buffer = p as *mut c_char;
    true
}

pub fn read_string(in_parcel: *const AParcel) -> Result<Option<String>, BinderStatus> {
    let mut ctx = StringCtx { buf: ptr::null_mut(), len: 0 };
    let rc = unsafe {
        AParcel_readString(
            in_parcel,
            &mut ctx as *mut StringCtx as *mut c_void,
            Some(string_allocator),
        )
    };
    if rc != STATUS_OK {
        return Err(rc);
    }
    if ctx.len < 0 || ctx.buf.is_null() {
        return Ok(None);
    }
    let bytes = unsafe { std::slice::from_raw_parts(ctx.buf, ctx.len as usize) };
    let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
    Ok(Some(String::from_utf8_lossy(&bytes[..end]).into_owned()))
}

struct BytesCtx {
    buf: *mut u8,
    len: i32,
}

impl Drop for BytesCtx {
    fn drop(&mut self) {
        if !self.buf.is_null() {
            unsafe {
                let layout = std::alloc::Layout::array::<u8>(self.len.max(0) as usize).unwrap_unchecked();
                std::alloc::dealloc(self.buf, layout);
            }
        }
    }
}

unsafe extern "C" fn byte_array_allocator(ctx: *mut c_void, len: i32, out_buffer: *mut *mut i8) -> bool {
    let ctx = &mut *(ctx as *mut BytesCtx);
    if len <= 0 {
        ctx.len = 0;
        ctx.buf = ptr::null_mut();
        return true;
    }
    let layout = match std::alloc::Layout::array::<u8>(len as usize) {
        Ok(l) => l,
        Err(_) => return false,
    };
    let p = std::alloc::alloc(layout);
    if p.is_null() {
        return false;
    }
    ctx.buf = p;
    ctx.len = len;
    *out_buffer = p as *mut i8;
    true
}

pub fn read_byte_array(in_parcel: *const AParcel) -> Result<Vec<u8>, BinderStatus> {
    let mut ctx = BytesCtx { buf: ptr::null_mut(), len: 0 };
    let rc = unsafe {
        AParcel_readByteArray(
            in_parcel,
            &mut ctx as *mut BytesCtx as *mut c_void,
            Some(byte_array_allocator),
        )
    };
    if rc != STATUS_OK {
        return Err(rc);
    }
    if ctx.buf.is_null() {
        return Ok(Vec::new());
    }
    Ok(unsafe { std::slice::from_raw_parts(ctx.buf, ctx.len as usize) }.to_vec())
}

struct Int32ArrayCtx {
    buf: *mut i32,
    len: i32,
}

impl Drop for Int32ArrayCtx {
    fn drop(&mut self) {
        if !self.buf.is_null() {
            unsafe {
                let layout = std::alloc::Layout::array::<i32>(self.len.max(0) as usize).unwrap_unchecked();
                std::alloc::dealloc(self.buf as *mut u8, layout);
            }
        }
    }
}

unsafe extern "C" fn int32_array_allocator(ctx: *mut c_void, len: i32, out_buffer: *mut *mut i32) -> bool {
    let ctx = &mut *(ctx as *mut Int32ArrayCtx);
    if len <= 0 {
        ctx.len = 0;
        ctx.buf = ptr::null_mut();
        return true;
    }
    let layout = match std::alloc::Layout::array::<i32>(len as usize) {
        Ok(l) => l,
        Err(_) => return false,
    };
    let p = std::alloc::alloc(layout) as *mut i32;
    if p.is_null() {
        return false;
    }
    ctx.buf = p;
    ctx.len = len;
    *out_buffer = p;
    true
}

pub fn read_int32_array(in_parcel: *const AParcel) -> Result<Vec<i32>, BinderStatus> {
    let mut ctx = Int32ArrayCtx { buf: ptr::null_mut(), len: 0 };
    let rc = unsafe {
        AParcel_readInt32Array(
            in_parcel,
            &mut ctx as *mut Int32ArrayCtx as *mut c_void,
            Some(int32_array_allocator),
        )
    };
    if rc != STATUS_OK {
        return Err(rc);
    }
    if ctx.buf.is_null() {
        return Ok(Vec::new());
    }
    Ok(unsafe { std::slice::from_raw_parts(ctx.buf, ctx.len as usize) }.to_vec())
}

pub const MAX_PARCEL_ARRAY_LEN: i32 = 4096;

pub fn read_string_array(in_parcel: *const AParcel) -> Result<Vec<String>, BinderStatus> {
    let len = read_i32(in_parcel)?;
    if len <= 0 {
        return Ok(Vec::new());
    }
    if len > MAX_PARCEL_ARRAY_LEN {
        return Err(-22); // STATUS_BAD_VALUE
    }
    let mut out = Vec::with_capacity(len as usize);
    for _ in 0..len {
        out.push(read_string(in_parcel)?.unwrap_or_default());
    }
    Ok(out)
}

/// Calls oneway IUrccCallback::onCallback (txn 1, FLAG_ONEWAY | FLAG_PRIVATE_LOCAL).
pub fn push_callback_event(callback: *mut AIBinder, items: &[urcc_service::core::ResState]) -> bool {
    if callback.is_null() {
        return false;
    }
    let mut in_parcel: *mut AParcel = ptr::null_mut();
    let rc = unsafe { AIBinder_prepareTransaction(callback, &mut in_parcel) };
    if rc != STATUS_OK || in_parcel.is_null() {
        return true;
    }
    let mut ok = write_i32(in_parcel, items.len() as i32).is_ok();
    if ok {
        for item in items {
            ok = write_one_request_data(in_parcel, item);
            if !ok {
                break;
            }
        }
    }
    if !ok {
        unsafe { AParcel_delete(in_parcel) };
        return false;
    }
    let mut out_parcel: *mut AParcel = ptr::null_mut();
    let rc = unsafe {
        AIBinder_transact(
            callback,
            FIRST_CALL_TRANSACTION,
            &mut in_parcel,
            &mut out_parcel,
            FLAG_ONEWAY | FLAG_PRIVATE_LOCAL,
        )
    };
    if !out_parcel.is_null() {
        unsafe { AParcel_delete(out_parcel) };
    }
    rc != -32 // STATUS_DEAD_OBJECT
}

pub fn data_size(parcel: *const AParcel) -> i32 {
    unsafe { AParcel_getDataSize(parcel) }
}

pub fn read_strong_binder(in_parcel: *const AParcel) -> Result<*mut AIBinder, BinderStatus> {
    let mut binder: *mut AIBinder = ptr::null_mut();
    let rc = unsafe { AParcel_readStrongBinder(in_parcel, &mut binder) };
    if rc == STATUS_OK { Ok(binder) } else { Err(rc) }
}

pub fn write_one_request_data(out: *mut AParcel, item: &urcc_service::core::ResState) -> bool {
    let start = match begin_parcelable(out) {
        Ok(s) => s,
        Err(_) => return false,
    };
    let ok = write_i32(out, item.res_id).is_ok()
        && write_i32(out, item.event_id).is_ok()
        && write_string(out, &item.res_value).is_ok()
        && write_string(out, &item.res_path).is_ok()
        && write_string(out, &item.desc).is_ok();
    if !ok {
        return false;
    }
    end_parcelable(out, start).is_ok()
}
