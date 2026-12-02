// Native URCC resource core for Samsung Galaxy A52s 5G (SM7325 / Adreno 642L).
//
// Kept in lockstep with src/UrccCore.cpp:
//   - Verified SM7325 CPU OPPs (policy0/4/7), Adreno 642L (180/320/450/560 MHz),
//     QCOM DDR/LLCC/UFS devfreq, Qualcomm core_ctl global_state ("First CPU:" /
//     "Busy%:"), WALT /proc/sys/kernel/sched_* nodes, and thermal_zone44.
//   - Zero MediaTek/Transsion nodes, zero popen()/dumpsys calls.
//   - Strictly std::stoi-safe numeric strings in res_Value and res_Path ("0").

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::sync::atomic::{AtomicI32, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use crate::io_shim as io;
use crate::table::{self, Kind};

const MAX_ACTIVE_LEASES: usize = 128;

const CORE_CTL: [&str; 4] = [
    "/sys/devices/system/cpu/cpu0/core_ctl",
    "/sys/devices/system/cpu/cpu4/core_ctl",
    "/sys/devices/system/cpu/cpu7/core_ctl",
    "/sys/devices/system/cpu/cpu7/core_ctl",
];
const CLUSTER_FIRST_CPU: [i32; 4] = [0, 4, 7, 7];

const POLICY0_OPPS: &[i64] = &[
    300_000, 691_200, 806_400, 940_800, 1_152_000, 1_324_800, 1_516_800, 1_651_200, 1_804_800,
];
const POLICY4_OPPS: &[i64] = &[
    691_200, 940_800, 1_228_800, 1_344_000, 1_516_800, 1_651_200, 1_900_800, 2_054_400, 2_131_200,
    2_400_000,
];
const POLICY7_OPPS: &[i64] = &[
    806_400, 1_056_000, 1_324_800, 1_516_800, 1_766_400, 1_862_400, 2_035_200, 2_208_000,
    2_380_800, 2_400_000,
];
const ADRENO642L_HZ: &[i64] = &[180_000_000, 320_000_000, 450_000_000, 560_000_000];
const SM7325_DDR_BW: &[i64] = &[762, 1720, 2086, 2597, 2929, 3879, 5161, 5931, 6515, 7980, 8136];
const SM7325_LLCC_BW: &[i64] = &[2288, 4577, 7110, 9155, 12298, 14236, 16265];
const SM7325_UFS_HZ: &[i64] = &[75_000_000, 300_000_000];

const KGSL_BUSY: &str = "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage";
const KGSL_DEVFREQ_MIN: &str = "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq";
const KGSL_DEVFREQ_MAX: &str = "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq";
const DRM_DPMS: &str = "/sys/class/drm/card0-DSI-1/dpms";
const BACKLIGHT_ACTUAL: &str = "/sys/class/backlight/panel0-backlight/actual_brightness";
const SCHED_UPMIGRATE: &str = "/proc/sys/kernel/sched_upmigrate";
const SCHED_DOWNMIGRATE: &str = "/proc/sys/kernel/sched_downmigrate";
const SCHED_COLOCATION: &str = "/proc/sys/kernel/sched_min_task_util_for_colocation";
const SCHED_WINDOW_TICKS: &str = "/proc/sys/kernel/sched_ravg_window_nr_ticks";
const CPU_BOOST_TOUCH: &str = "/sys/devices/system/cpu/cpu_boost/sched_boost_on_input";

const WRITABLE_PREFIXES: &[&str] = &[
    "/sys/devices/system/cpu/cpufreq/",
    "/sys/devices/system/cpu/cpu0/core_ctl/",
    "/sys/devices/system/cpu/cpu4/core_ctl/",
    "/sys/devices/system/cpu/cpu7/core_ctl/",
    "/sys/devices/system/cpu/cpu_boost/",
    "/sys/class/kgsl/kgsl-3d0/",
    "/sys/class/devfreq/3d00000.qcom,kgsl-3d0/",
    "/sys/class/devfreq/kgsl-busmon/",
    "/sys/class/devfreq/soc:qcom,",
    "/sys/class/devfreq/1d84000.ufshc/",
    "/sys/class/devfreq/18590100.qcom,",
    "/sys/class/thermal/",
    "/proc/sys/kernel/sched_",
    "/dev/cpuset/",
    "/dev/cpuctl/",
];

static SCREEN_OFF_STATE: AtomicI32 = AtomicI32::new(-1);
static POWER_MODE_STATE: AtomicI32 = AtomicI32::new(0);
static BOUNCING_STATE: AtomicI32 = AtomicI32::new(0);
static FPSGO_STATE: AtomicI32 = AtomicI32::new(0);

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ResState {
    pub res_id: i32,
    pub event_id: i32,
    pub res_value: String,
    pub res_path: String,
    pub desc: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LeaseEntry {
    pub node_path: String,
    pub value: i64,
}

pub fn has_control_chars(value: &str) -> bool {
    value.bytes().any(|b| (b < 0x20 && b != b'\t') || b == 0x7f)
}

pub fn is_reversible_floor_node(path: &str) -> bool {
    (path.starts_with("/sys/devices/system/cpu/cpufreq/") && path.ends_with("/scaling_min_freq"))
        || path == KGSL_DEVFREQ_MIN
        || (path.starts_with("/sys/class/devfreq/") && path.ends_with("/min_freq"))
        || (path.starts_with("/sys/devices/system/cpu/cpu") && path.ends_with("/core_ctl/min_cpus"))
}

struct ActiveLease {
    entries: Vec<LeaseEntry>,
    expires_at: Option<Instant>,
}

struct LeaseState {
    sysfs_root: String,
    leases: BTreeMap<i32, ActiveLease>,
    baselines: HashMap<String, i64>,
    stop: bool,
    timer_started: bool,
}

pub struct LeaseManager {
    inner: Arc<(Mutex<LeaseState>, Condvar)>,
    timer: Mutex<Option<thread::JoinHandle<()>>>,
}

impl LeaseManager {
    pub fn new(sysfs_root: impl Into<String>) -> Self {
        Self {
            inner: Arc::new((
                Mutex::new(LeaseState {
                    sysfs_root: sysfs_root.into(),
                    leases: BTreeMap::new(),
                    baselines: HashMap::new(),
                    stop: false,
                    timer_started: false,
                }),
                Condvar::new(),
            )),
            timer: Mutex::new(None),
        }
    }

    fn full_path(root: &str, abs: &str) -> String {
        if root.is_empty() {
            abs.to_string()
        } else {
            format!("{}{}", root, abs)
        }
    }

    fn baseline_for_node(root: &str, baselines: &HashMap<String, i64>, node_path: &str) -> i64 {
        if let Some(&v) = baselines.get(node_path) {
            return v;
        }
        if node_path.starts_with("/sys/devices/system/cpu/cpufreq/")
            && node_path.ends_with("/scaling_min_freq")
        {
            let dir = node_path.rsplit_once('/').unwrap().0;
            let avail_p = Self::full_path(root, &format!("{}/scaling_available_frequencies", dir));
            let avail = read_freq_table(&avail_p, fallback_opps(dir));
            return avail.first().copied().unwrap_or(300_000);
        }
        if node_path == KGSL_DEVFREQ_MIN
            || node_path == "/sys/class/devfreq/3d00000.qcom,kgsl-3d0/min_freq"
        {
            return ADRENO642L_HZ[0];
        }
        if node_path.starts_with("/sys/class/devfreq/") && node_path.ends_with("/min_freq") {
            let dir = node_path.rsplit_once('/').unwrap().0;
            let avail_p = Self::full_path(root, &format!("{}/available_frequencies", dir));
            let avail = read_freq_table(&avail_p, fallback_devfreq_opps(node_path));
            return avail.first().copied().unwrap_or(SM7325_DDR_BW[0]);
        }
        if node_path.ends_with("/core_ctl/min_cpus") {
            if let Some((min_v, max_v, stock_def)) = core_ctl_bounds(node_path) {
                let p = Self::full_path(root, node_path);
                if let Some(cur) = read_first_int(&p) {
                    return cur.clamp(min_v, max_v);
                }
                return stock_def;
            }
        }
        0
    }

    fn recompute_floor(state: &LeaseState, node_path: &str) {
        if !is_reversible_floor_node(node_path) {
            return;
        }
        let mut target = Self::baseline_for_node(&state.sysfs_root, &state.baselines, node_path);
        for lease in state.leases.values() {
            for e in &lease.entries {
                if e.node_path == node_path && e.value > target {
                    target = e.value;
                }
            }
        }
        if node_path.starts_with("/sys/devices/system/cpu/cpufreq/")
            && node_path.ends_with("/scaling_min_freq")
        {
            let dir = node_path.rsplit_once('/').unwrap().0;
            let max_p = Self::full_path(&state.sysfs_root, &format!("{}/scaling_max_freq", dir));
            if let Some(cur_max) = read_first_int(&max_p) {
                if cur_max > 0 && target > cur_max {
                    let avail_p =
                        Self::full_path(&state.sysfs_root, &format!("{}/scaling_available_frequencies", dir));
                    let avail = read_freq_table(&avail_p, fallback_opps(dir));
                    target = clamp_to_max_opp(target, cur_max, &avail);
                }
            }
        }
        let full = Self::full_path(&state.sysfs_root, node_path);
        let _ = io::write_file(&full, &target.to_string());
    }

    fn ensure_timer(&self) {
        let mut slot = self.timer.lock().unwrap_or_else(|p| p.into_inner());
        if slot.is_none() {
            let shared = Arc::clone(&self.inner);
            *slot = Some(
                thread::Builder::new()
                    .name("UrccLeaseTimer".into())
                    .spawn(move || Self::timer_loop(shared))
                    .expect("lease timer thread"),
            );
        }
    }

    fn timer_loop(shared: Arc<(Mutex<LeaseState>, Condvar)>) {
        let (lock, cv) = &*shared;
        let mut st = lock.lock().unwrap_or_else(|p| p.into_inner());
        while !st.stop {
            let earliest = st
                .leases
                .values()
                .filter_map(|l| l.expires_at)
                .min();
            match earliest {
                None => {
                    st = cv.wait(st).unwrap_or_else(|p| p.into_inner());
                }
                Some(deadline) => {
                    let now = Instant::now();
                    if deadline > now {
                        let (new_st, _) = cv
                            .wait_timeout(st, deadline - now)
                            .unwrap_or_else(|p| p.into_inner());
                        st = new_st;
                        if st.stop {
                            break;
                        }
                    }
                    let cur = Instant::now();
                    let mut affected = BTreeSet::new();
                    let expired_keys: Vec<i32> = st
                        .leases
                        .iter()
                        .filter_map(|(&h, l)| match l.expires_at {
                            Some(exp) if exp <= cur => Some(h),
                            _ => None,
                        })
                        .collect();
                    for h in expired_keys {
                        if let Some(removed) = st.leases.remove(&h) {
                            for e in removed.entries {
                                affected.insert(e.node_path);
                            }
                        }
                    }
                    for node in affected {
                        Self::recompute_floor(&st, &node);
                    }
                }
            }
        }
    }

    pub fn record_lease(&self, handle: i32, entries: Vec<LeaseEntry>, duration_ms: i64) {
        if handle <= 0 {
            return;
        }
        let mut start_timer = false;
        let mut notify = false;
        {
            let (lock, cv) = &*self.inner;
            let mut st = lock.lock().unwrap_or_else(|p| p.into_inner());
            let now = Instant::now();
            let mut touched = BTreeSet::new();

            let expired: Vec<i32> = st
                .leases
                .iter()
                .filter_map(|(&h, l)| match l.expires_at {
                    Some(exp) if exp <= now => Some(h),
                    _ => None,
                })
                .collect();
            for h in expired {
                if let Some(old) = st.leases.remove(&h) {
                    for e in old.entries {
                        touched.insert(e.node_path);
                    }
                }
            }

            if let Some(prev) = st.leases.get(&handle) {
                for e in &prev.entries {
                    touched.insert(e.node_path.clone());
                }
                if entries.is_empty() {
                    st.leases.remove(&handle);
                    for node in touched {
                        Self::recompute_floor(&st, &node);
                    }
                    return;
                }
            } else if entries.is_empty() {
                return;
            } else if st.leases.len() >= MAX_ACTIVE_LEASES {
                if let Some(&oldest) = st.leases.keys().next() {
                    if let Some(old) = st.leases.remove(&oldest) {
                        for e in old.entries {
                            touched.insert(e.node_path);
                        }
                    }
                }
            }

            let mut filtered = Vec::new();
            for e in entries {
                if !is_reversible_floor_node(&e.node_path) {
                    continue;
                }
                if !st.baselines.contains_key(&e.node_path) {
                    let base = Self::baseline_for_node(&st.sysfs_root, &st.baselines, &e.node_path);
                    st.baselines.insert(e.node_path.clone(), base);
                }
                touched.insert(e.node_path.clone());
                filtered.push(e);
            }

            if !filtered.is_empty() {
                let expires_at = if duration_ms > 0 {
                    if !st.timer_started {
                        st.timer_started = true;
                        start_timer = true;
                    }
                    notify = true;
                    Some(now + Duration::from_millis(duration_ms as u64))
                } else {
                    None
                };
                st.leases.insert(
                    handle,
                    ActiveLease {
                        entries: filtered,
                        expires_at,
                    },
                );
            } else {
                st.leases.remove(&handle);
            }
            for node in touched {
                Self::recompute_floor(&st, &node);
            }
            if notify {
                cv.notify_one();
            }
        }
        if start_timer {
            self.ensure_timer();
        }
    }

    pub fn release_lease(&self, handle: i32) {
        let (lock, _) = &*self.inner;
        let mut st = lock.lock().unwrap_or_else(|p| p.into_inner());
        if let Some(removed) = st.leases.remove(&handle) {
            let affected: BTreeSet<String> =
                removed.entries.into_iter().map(|e| e.node_path).collect();
            for node in affected {
                Self::recompute_floor(&st, &node);
            }
        }
    }

    pub fn active_lease_count(&self) -> usize {
        let (lock, _) = &*self.inner;
        lock.lock().unwrap_or_else(|p| p.into_inner()).leases.len()
    }
}

impl Drop for LeaseManager {
    fn drop(&mut self) {
        {
            let (lock, cv) = &*self.inner;
            let mut st = lock.lock().unwrap_or_else(|p| p.into_inner());
            st.stop = true;
            cv.notify_all();
        }
        if let Some(handle) = self.timer.lock().unwrap_or_else(|p| p.into_inner()).take() {
            let _ = handle.join();
        }
    }
}

pub struct UrccCore;

impl UrccCore {
    pub fn new() -> Self {
        UrccCore
    }

    pub fn set_screen_off(off: bool) {
        SCREEN_OFF_STATE.store(if off { 1 } else { 0 }, Ordering::Relaxed);
    }

    pub fn set_power_mode(mode: i32) {
        POWER_MODE_STATE.store(mode, Ordering::Relaxed);
    }

    pub fn power_mode() -> i32 {
        POWER_MODE_STATE.load(Ordering::Relaxed)
    }

    pub fn name_of(id: u32) -> &'static str {
        table::name_of(id)
    }

    pub fn path_of(id: u32) -> String {
        match table::find(id) {
            Some(r) => r.path.unwrap_or("0").to_string(),
            None => "0".to_string(),
        }
    }

    pub fn is_safe_path(path: &str) -> bool {
        if !path.starts_with('/') || path.contains('\0') || path.contains('\\') {
            return false;
        }
        !path.split('/').any(|seg| seg == "..")
    }

    pub fn read_node(path: &str) -> String {
        if !Self::is_safe_path(path) {
            return "-1".to_string();
        }
        if path == KGSL_BUSY {
            return io::read_file(path)
                .and_then(|raw| parse_gpu_busy_percent(&raw))
                .map(|v| v.to_string())
                .unwrap_or_else(|| "-1".to_string());
        }
        io::read_file(path).unwrap_or_else(|| "-1".to_string())
    }

    pub fn write_node(path: &str, value: &str) -> bool {
        Self::write_node_with_lease(path, value, None).is_ok()
    }

    pub fn write_node_with_lease(
        path: &str,
        value: &str,
        out_lease: Option<&mut Option<LeaseEntry>>,
    ) -> Result<(), String> {
        if !Self::is_safe_path(path) {
            return Err("unsafe path".to_string());
        }
        if !WRITABLE_PREFIXES.iter().any(|p| path.starts_with(p)) {
            return Err(format!("disallowed path: {}", path));
        }
        write_sanitized_node(path, value, out_lease)
    }

    pub fn read(id: u32) -> String {
        let r = match table::find(id) {
            Some(r) => r,
            None => return "-1".to_string(),
        };
        match r.kind {
            Kind::Read | Kind::Write | Kind::ReadWrite => match r.path {
                Some(path) => io::read_file(path).unwrap_or_else(|| "-1".to_string()),
                None => Self::derive(r.action),
            },
            Kind::Derived | Kind::Applied => Self::derive(r.action),
        }
    }

    fn derive(action: Option<&str>) -> String {
        let what = match action {
            Some(a) => a,
            None => return "-1".to_string(),
        };
        match what {
            "cluster_active_0" | "cluster_active_1" | "cluster_active_2" | "cluster_active_3" => {
                let idx: usize = what[15..].parse().unwrap();
                read_cluster_active(idx)
            }
            "cluster_load_0" | "cluster_load_1" | "cluster_load_2" | "cluster_load_3" => {
                let idx: usize = what[13..].parse().unwrap();
                read_cluster_load(idx)
            }
            "core_ctl_busy_up_0" | "core_ctl_busy_up_1" | "core_ctl_busy_up_2" => {
                let idx: usize = what[16..].parse().unwrap();
                read_first_int(&format!("{}/busy_up_thres", CORE_CTL[idx]))
                    .map(|v| v.to_string())
                    .unwrap_or_else(|| "-1".to_string())
            }
            "gpu_busy" => io::read_file(KGSL_BUSY)
                .and_then(|raw| parse_gpu_busy_percent(&raw))
                .map(|v| v.to_string())
                .unwrap_or_else(|| "-1".to_string()),
            "gpu_min_mhz" => read_kgsl_mhz(KGSL_DEVFREQ_MIN),
            "gpu_max_mhz" => read_kgsl_mhz(KGSL_DEVFREQ_MAX),
            "sched_upmigrate" => read_first_int(SCHED_UPMIGRATE)
                .map(|v| v.to_string())
                .unwrap_or_else(|| "-1".to_string()),
            "sched_downmigrate" => read_first_int(SCHED_DOWNMIGRATE)
                .map(|v| v.to_string())
                .unwrap_or_else(|| "-1".to_string()),
            "colocation" => read_first_int(SCHED_COLOCATION)
                .map(|v| v.to_string())
                .unwrap_or_else(|| "-1".to_string()),
            "window_ticks" => read_first_int(SCHED_WINDOW_TICKS)
                .map(|v| v.to_string())
                .unwrap_or_else(|| "-1".to_string()),
            "touch_boost" => read_first_int(CPU_BOOST_TOUCH)
                .map(|v| v.to_string())
                .unwrap_or_else(|| "-1".to_string()),
            "screen_off" => read_screen_off(),
            "bouncing_enable" => BOUNCING_STATE.load(Ordering::Relaxed).to_string(),
            "fpsgo_onoff" => FPSGO_STATE.load(Ordering::Relaxed).to_string(),
            "virtual_zero" => "0".to_string(),
            "thermal_cdev_weight" => "-1".to_string(),
            _ => "-1".to_string(),
        }
    }

    pub fn apply(id: u32, value: &str) -> Result<(), String> {
        Self::apply_with_lease(id, value, None)
    }

    pub fn apply_with_lease(
        id: u32,
        value: &str,
        out_lease: Option<&mut Option<LeaseEntry>>,
    ) -> Result<(), String> {
        let r = match table::find(id) {
            Some(r) => r,
            None => return Err("unknown resource".to_string()),
        };
        if matches!(r.kind, Kind::ReadWrite | Kind::Write) {
            if let Some(path) = r.path {
                return write_sanitized_node(path, value, out_lease);
            }
        }
        if r.kind == Kind::Read {
            return Err(format!("read-only resource: {}", r.name));
        }
        let action = r.action.ok_or_else(|| format!("no action for {}", r.name))?;
        match action {
            "gpu_min_mhz" => {
                let hz = sanitize_gpu_freq_hz(value, false, true)?;
                if let Some(slot) = out_lease {
                    *slot = Some(LeaseEntry {
                        node_path: KGSL_DEVFREQ_MIN.to_string(),
                        value: hz,
                    });
                    return Ok(());
                }
                if io::write_file(KGSL_DEVFREQ_MIN, &hz.to_string()) {
                    Ok(())
                } else {
                    Err(format!("write failed: {}", KGSL_DEVFREQ_MIN))
                }
            }
            "gpu_max_mhz" => {
                let _ = sanitize_gpu_freq_hz(value, true, true)?;
                Ok(())
            }
            "sched_upmigrate" | "sched_downmigrate" => {
                let path = if action == "sched_upmigrate" {
                    SCHED_UPMIGRATE
                } else {
                    SCHED_DOWNMIGRATE
                };
                let tokens: Vec<&str> = value.split_whitespace().collect();
                if tokens.is_empty() || tokens.len() > 2 {
                    return Err(format!("invalid migrate value: {}", value));
                }
                let mut a: i64 = tokens[0]
                    .parse()
                    .map_err(|_| format!("invalid migrate value: {}", value))?;
                let mut b: i64 = if tokens.len() == 2 {
                    tokens[1]
                        .parse()
                        .map_err(|_| format!("invalid migrate pair: {}", value))?
                } else {
                    a
                };
                if a <= 0 || b <= 0 {
                    if action == "sched_upmigrate" {
                        a = 94;
                        b = 94;
                    } else {
                        a = 65;
                        b = 85;
                    }
                } else {
                    a = a.clamp(1, 100);
                    b = b.clamp(1, 100);
                }
                if io::write_file(path, &format!("{} {}", a, b)) {
                    Ok(())
                } else {
                    Err(format!("write failed: {}", path))
                }
            }
            "colocation" => {
                let raw: i64 = value
                    .trim()
                    .parse()
                    .map_err(|_| format!("invalid colocation value: {}", value))?;
                let v = if raw <= 0 { 35 } else { raw.clamp(1, 1024) };
                if io::write_file(SCHED_COLOCATION, &v.to_string()) {
                    Ok(())
                } else {
                    Err(format!("write failed: {}", SCHED_COLOCATION))
                }
            }
            "window_ticks" => {
                let raw: i64 = value
                    .trim()
                    .parse()
                    .map_err(|_| format!("invalid window_ticks value: {}", value))?;
                let v = if raw <= 0 { 4 } else { raw.clamp(1, 8) };
                if io::write_file(SCHED_WINDOW_TICKS, &v.to_string()) {
                    Ok(())
                } else {
                    Err(format!("write failed: {}", SCHED_WINDOW_TICKS))
                }
            }
            "touch_boost" => {
                let on = parse_touch_boost_value(value)
                    .ok_or_else(|| format!("invalid touch_boost value: {}", value))?;
                if io::write_file(CPU_BOOST_TOUCH, if on { "1" } else { "0" }) {
                    Ok(())
                } else {
                    Err(format!("write failed: {}", CPU_BOOST_TOUCH))
                }
            }
            "bouncing_enable" => {
                let raw: i64 = value
                    .trim()
                    .parse()
                    .map_err(|_| format!("invalid bouncing_enable value: {}", value))?;
                BOUNCING_STATE.store(if raw > 0 { 1 } else { 0 }, Ordering::Relaxed);
                Ok(())
            }
            "fpsgo_onoff" => {
                let on = if let Ok(v) = value.trim().parse::<i64>() {
                    v != 0
                } else {
                    value.trim() == "force on"
                };
                FPSGO_STATE.store(if on { 1 } else { 0 }, Ordering::Relaxed);
                Ok(())
            }
            a if a.starts_with("core_ctl_busy_up_") => Ok(()),
            _ => Err(format!("unhandled action for {}", r.name)),
        }
    }
}

impl Default for UrccCore {
    fn default() -> Self {
        Self::new()
    }
}

fn read_first_int(path: &str) -> Option<i64> {
    let text = io::read_file(path)?;
    text.split_whitespace().next()?.parse::<i64>().ok()
}

fn read_cluster_active(idx: usize) -> String {
    if let Some(n) = read_first_int(&format!("{}/active_cpus", CORE_CTL[idx])) {
        return n.to_string();
    }
    if let Some(state) = io::read_file(format!("{}/global_state", CORE_CTL[idx])) {
        if let Some(n) = parse_qcom_core_ctl_active(&state, CLUSTER_FIRST_CPU[idx]) {
            return n.to_string();
        }
    }
    "-1".to_string()
}

fn read_cluster_load(idx: usize) -> String {
    if let Some(state) = io::read_file(format!("{}/global_state", CORE_CTL[0])) {
        if let Some(pct) = parse_qcom_core_ctl_load(&state, CLUSTER_FIRST_CPU[idx]) {
            return pct.to_string();
        }
    }
    "-1".to_string()
}

pub fn parse_qcom_core_ctl_load(state: &str, first_cpu: i32) -> Option<i64> {
    let mut cur_first: Option<i32> = None;
    let mut sum = 0i64;
    let mut count = 0i64;
    for line in state.lines() {
        let t = line.trim();
        if t.starts_with("CPU") && t.len() >= 4 && t.as_bytes()[3].is_ascii_digit() {
            cur_first = None;
        } else if let Some(rest) = t.strip_prefix("First CPU:") {
            cur_first = rest.trim().parse::<i32>().ok();
        } else if cur_first == Some(first_cpu) {
            if let Some(rest) = t.strip_prefix("Busy%:") {
                if let Ok(v) = rest.trim().parse::<i64>() {
                    sum += v.clamp(0, 100);
                    count += 1;
                }
            }
        }
    }
    if count == 0 {
        None
    } else {
        Some(sum / count)
    }
}

pub fn parse_qcom_core_ctl_active(state: &str, first_cpu: i32) -> Option<i64> {
    let mut cur_first: Option<i32> = None;
    for line in state.lines() {
        let t = line.trim();
        if t.starts_with("CPU") && t.len() >= 4 && t.as_bytes()[3].is_ascii_digit() {
            cur_first = None;
        } else if let Some(rest) = t.strip_prefix("First CPU:") {
            cur_first = rest.trim().parse::<i32>().ok();
        } else if cur_first == Some(first_cpu) {
            if let Some(rest) = t.strip_prefix("Active CPUs:") {
                if let Ok(v) = rest.trim().parse::<i64>() {
                    return Some(v);
                }
            }
        }
    }
    None
}

pub fn parse_gpu_busy_percent(raw: &str) -> Option<i64> {
    let t = raw.trim().trim_end_matches('%').trim();
    t.parse::<i64>().ok().map(|v| v.clamp(0, 100))
}

pub fn parse_touch_boost_value(raw: &str) -> Option<bool> {
    let t = raw.trim();
    let num = t.strip_prefix("enable ").unwrap_or(t).trim();
    num.parse::<i64>().ok().map(|v| v != 0)
}

fn read_kgsl_mhz(node: &str) -> String {
    match read_first_int(node) {
        Some(hz) if hz > 0 => (hz / 1_000_000).to_string(),
        _ => "-1".to_string(),
    }
}

fn read_screen_off() -> String {
    match SCREEN_OFF_STATE.load(Ordering::Relaxed) {
        0 => return "0".to_string(),
        1 => return "1".to_string(),
        _ => {}
    }
    if let Some(dpms) = io::read_file(DRM_DPMS) {
        match dpms.trim() {
            "Off" | "Suspend" | "Standby" => return "1".to_string(),
            "On" => return "0".to_string(),
            _ => {}
        }
    }
    if let Some(bright) = read_first_int(BACKLIGHT_ACTUAL) {
        return if bright <= 0 { "1" } else { "0" }.to_string();
    }
    "-1".to_string()
}

pub fn fill_state(id: u32) -> ResState {
    let raw = UrccCore::read(id);
    let name = UrccCore::name_of(id);
    let value = if raw.is_empty() {
        "-1".to_string()
    } else {
        raw
    };
    ResState {
        res_id: id as i32,
        event_id: 0,
        res_value: value,
        res_path: "0".to_string(),
        desc: name.to_string(),
    }
}

fn is_thermal_throttle_node(path: &str) -> bool {
    path.starts_with("/sys/class/thermal/")
        || path.ends_with("/scaling_max_freq")
        || path.ends_with("/devfreq/max_freq")
        || (path.starts_with("/sys/class/devfreq/") && path.ends_with("/max_freq"))
        || path == "/sys/class/kgsl/kgsl-3d0/max_gpuclk"
        || path.ends_with("/thermal_up_thres")
}

pub fn snap_to_table(target: i64, table: &[i64]) -> i64 {
    if table.is_empty() {
        return target;
    }
    let mut best = table[0];
    let mut best_diff = target.abs_diff(best);
    for &v in table {
        let diff = target.abs_diff(v);
        if diff < best_diff || (diff == best_diff && v > best) {
            best = v;
            best_diff = diff;
        }
    }
    best
}

fn clamp_to_max_opp(target: i64, cur_max: i64, avail: &[i64]) -> i64 {
    if cur_max <= 0 || target <= cur_max {
        return target;
    }
    avail
        .iter()
        .copied()
        .filter(|&v| v <= cur_max)
        .max()
        .unwrap_or(cur_max)
}

fn fallback_devfreq_opps(path: &str) -> &'static [i64] {
    if path == "/sys/class/devfreq/3d00000.qcom,kgsl-3d0/min_freq"
        || path.starts_with("/sys/class/devfreq/kgsl-busmon/")
    {
        ADRENO642L_HZ
    } else if path.starts_with("/sys/class/devfreq/soc:qcom,cpu-cpu-llcc-bw/") {
        SM7325_LLCC_BW
    } else if path.starts_with("/sys/class/devfreq/1d84000.ufshc/") {
        SM7325_UFS_HZ
    } else {
        SM7325_DDR_BW
    }
}

fn core_ctl_bounds(path: &str) -> Option<(i64, i64, i64)> {
    if path.starts_with("/sys/devices/system/cpu/cpu0/core_ctl/") {
        Some((1, 4, 1))
    } else if path.starts_with("/sys/devices/system/cpu/cpu4/core_ctl/") {
        Some((0, 3, 2))
    } else if path.starts_with("/sys/devices/system/cpu/cpu7/core_ctl/") {
        Some((0, 1, 0))
    } else {
        None
    }
}

fn read_freq_table(avail_path: &str, fallback: &[i64]) -> Vec<i64> {
    if let Some(text) = io::read_file(avail_path) {
        let mut vals: Vec<i64> = text
            .split_whitespace()
            .filter_map(|t| t.parse::<i64>().ok())
            .filter(|&v| v > 0)
            .collect();
        if !vals.is_empty() {
            vals.sort_unstable();
            vals.dedup();
            return vals;
        }
    }
    fallback.to_vec()
}

fn fallback_opps(policy_dir: &str) -> &'static [i64] {
    match policy_dir.rsplit('/').next() {
        Some("policy0") => POLICY0_OPPS,
        Some("policy4") => POLICY4_OPPS,
        Some("policy7") => POLICY7_OPPS,
        _ => POLICY0_OPPS,
    }
}

pub fn sanitize_cpufreq_write(
    value: &str,
    is_max: bool,
    avail: &[i64],
) -> Result<i64, String> {
    let raw = value
        .trim()
        .parse::<i64>()
        .map_err(|_| format!("invalid cpufreq value: {}", value))?;
    if avail.is_empty() {
        return Err("empty cpufreq OPP table".to_string());
    }
    let min_freq = *avail.iter().min().unwrap();
    let max_freq = *avail.iter().max().unwrap();
    if raw <= 0 {
        return Ok(if is_max { max_freq } else { min_freq });
    }
    if raw <= 100 {
        return Err(format!("ignoring non-kHz cpufreq level: {}", raw));
    }
    let khz = if raw <= 10_000 {
        raw.saturating_mul(1_000)
    } else {
        raw
    };
    Ok(snap_to_table(khz.clamp(min_freq, max_freq), avail))
}

pub fn sanitize_gpu_freq_hz(
    value: &str,
    is_max: bool,
    input_is_mhz: bool,
) -> Result<i64, String> {
    let raw = value
        .trim()
        .parse::<i64>()
        .map_err(|_| format!("invalid GPU freq value: {}", value))?;
    if raw <= 0 {
        return Ok(if is_max {
            *ADRENO642L_HZ.last().unwrap()
        } else {
            ADRENO642L_HZ[0]
        });
    }
    if raw <= 100 {
        return Err(format!("ignoring non-frequency GPU level: {}", raw));
    }
    let hz = if input_is_mhz && raw <= 10_000 {
        raw.saturating_mul(1_000_000)
    } else if raw <= 10_000 {
        raw.saturating_mul(1_000_000)
    } else if raw <= 10_000_000 {
        raw.saturating_mul(1_000)
    } else {
        raw
    };
    let clamped = hz.clamp(ADRENO642L_HZ[0], *ADRENO642L_HZ.last().unwrap());
    Ok(snap_to_table(clamped, ADRENO642L_HZ))
}

pub fn is_valid_cpuset_mask(value: &str) -> bool {
    let t = value.trim();
    if t.is_empty() || t.len() > 32 {
        return false;
    }
    for tok in t.split(',') {
        if tok.is_empty() {
            return false;
        }
        if let Some((a, b)) = tok.split_once('-') {
            if b.contains('-') {
                return false;
            }
            match (a.parse::<i64>(), b.parse::<i64>()) {
                (Ok(lo), Ok(hi)) if (0..=7).contains(&lo) && (0..=7).contains(&hi) && lo <= hi => {}
                _ => return false,
            }
        } else {
            match tok.parse::<i64>() {
                Ok(cpu) if (0..=7).contains(&cpu) => {}
                _ => return false,
            }
        }
    }
    true
}

fn write_sanitized_node(
    path: &str,
    value: &str,
    out_lease: Option<&mut Option<LeaseEntry>>,
) -> Result<(), String> {
    if is_thermal_throttle_node(path) {
        return Ok(());
    }
    if let Some((dir, leaf)) = path.rsplit_once('/') {
        if path.starts_with("/sys/devices/system/cpu/cpufreq/") && leaf == "scaling_min_freq" {
            let avail = read_freq_table(&format!("{}/scaling_available_frequencies", dir), fallback_opps(dir));
            let mut freq = sanitize_cpufreq_write(value, false, &avail)?;
            if let Some(cur_max) = read_first_int(&format!("{}/scaling_max_freq", dir)) {
                freq = clamp_to_max_opp(freq, cur_max, &avail);
            }
            if let Some(slot) = out_lease {
                *slot = Some(LeaseEntry {
                    node_path: path.to_string(),
                    value: freq,
                });
                return Ok(());
            }
            return if io::write_file(path, &freq.to_string()) {
                Ok(())
            } else {
                Err(format!("write failed: {}", path))
            };
        }
    }
    if path == KGSL_DEVFREQ_MIN || path == "/sys/class/devfreq/3d00000.qcom,kgsl-3d0/min_freq" {
        let hz = sanitize_gpu_freq_hz(value, false, false)?;
        if let Some(slot) = out_lease {
            *slot = Some(LeaseEntry {
                node_path: path.to_string(),
                value: hz,
            });
            return Ok(());
        }
        return if io::write_file(path, &hz.to_string()) {
            Ok(())
        } else {
            Err(format!("write failed: {}", path))
        };
    }
    if matches!(
        path,
        "/sys/class/kgsl/kgsl-3d0/min_pwrlevel"
            | "/sys/class/kgsl/kgsl-3d0/max_pwrlevel"
            | "/sys/class/kgsl/kgsl-3d0/default_pwrlevel"
    ) {
        let lvl = value
            .trim()
            .parse::<i64>()
            .map_err(|_| format!("invalid pwrlevel: {}", value))?
            .clamp(0, 3);
        return if io::write_file(path, &lvl.to_string()) {
            Ok(())
        } else {
            Err(format!("write failed: {}", path))
        };
    }
    if path.starts_with("/sys/class/devfreq/") && path.ends_with("/min_freq") {
        let dir = path.rsplit_once('/').unwrap().0;
        let avail = read_freq_table(&format!("{}/available_frequencies", dir), fallback_devfreq_opps(path));
        let raw = value
            .trim()
            .parse::<i64>()
            .map_err(|_| format!("invalid devfreq value: {}", value))?;
        let freq = if raw <= 0 {
            avail[0]
        } else {
            snap_to_table(raw.clamp(avail[0], *avail.last().unwrap()), &avail)
        };
        if let Some(slot) = out_lease {
            *slot = Some(LeaseEntry {
                node_path: path.to_string(),
                value: freq,
            });
            return Ok(());
        }
        return if io::write_file(path, &freq.to_string()) {
            Ok(())
        } else {
            Err(format!("write failed: {}", path))
        };
    }
    if path.ends_with("/core_ctl/min_cpus") || path.ends_with("/core_ctl/max_cpus") {
        let (min_v, max_v, _) =
            core_ctl_bounds(path).ok_or_else(|| format!("unsupported core_ctl: {}", path))?;
        let raw = value
            .trim()
            .parse::<i64>()
            .map_err(|_| format!("invalid core_ctl value: {}", value))?;
        let is_max = path.ends_with("/max_cpus");
        let clamped = if raw < 0 {
            if is_max { max_v } else { min_v }
        } else {
            raw.clamp(min_v, max_v)
        };
        if !is_max {
            if let Some(slot) = out_lease {
                *slot = Some(LeaseEntry {
                    node_path: path.to_string(),
                    value: clamped,
                });
                return Ok(());
            }
        }
        return if io::write_file(path, &clamped.to_string()) {
            Ok(())
        } else {
            Err(format!("write failed: {}", path))
        };
    }
    if path.starts_with("/dev/cpuset/") && path.ends_with("/cpus") {
        if !is_valid_cpuset_mask(value) {
            return Err(format!("invalid cpuset mask: {}", value));
        }
    }
    if path == "/proc/sys/kernel/sched_group_upmigrate"
        || path == "/proc/sys/kernel/sched_group_downmigrate"
    {
        let raw = value
            .trim()
            .parse::<i64>()
            .map_err(|_| format!("invalid sched_group migrate: {}", value))?;
        let v = if raw <= 0 {
            if path == "/proc/sys/kernel/sched_group_upmigrate" {
                100
            } else {
                85
            }
        } else {
            raw.clamp(1, 100)
        };
        return if io::write_file(path, &v.to_string()) {
            Ok(())
        } else {
            Err(format!("write failed: {}", path))
        };
    }
    let trimmed = value.trim();
    if trimmed.is_empty() || has_control_chars(trimmed) {
        return Err("empty or control-char write value".to_string());
    }
    if io::write_file(path, trimmed) {
        Ok(())
    } else {
        Err(format!("write failed: {}", path))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sanitize_sm7325_cpufreq_snaps_to_exact_opps() {
        assert_eq!(sanitize_cpufreq_write("0", true, POLICY0_OPPS), Ok(1_804_800));
        assert_eq!(sanitize_cpufreq_write("-1", false, POLICY0_OPPS), Ok(300_000));
        assert!(sanitize_cpufreq_write("4", true, POLICY0_OPPS).is_err());
        assert!(sanitize_cpufreq_write("100", true, POLICY0_OPPS).is_err());
        assert_eq!(sanitize_cpufreq_write("1200", false, POLICY0_OPPS), Ok(1_152_000));
        assert_eq!(sanitize_cpufreq_write("1500000", false, POLICY0_OPPS), Ok(1_516_800));
        assert_eq!(sanitize_cpufreq_write("9999999", true, POLICY0_OPPS), Ok(1_804_800));
        assert!(sanitize_cpufreq_write("1500abc", false, POLICY0_OPPS).is_err());
        assert_eq!(sanitize_cpufreq_write("1900000", false, POLICY4_OPPS), Ok(1_900_800));
        assert_eq!(sanitize_cpufreq_write("3000000", true, POLICY7_OPPS), Ok(2_400_000));
    }

    #[test]
    fn sanitize_adreno642l_gpu_clamps_strictly_to_4_steps() {
        assert_eq!(sanitize_gpu_freq_hz("0", false, true), Ok(180_000_000));
        assert_eq!(sanitize_gpu_freq_hz("-1", true, true), Ok(560_000_000));
        assert_eq!(sanitize_gpu_freq_hz("300", false, true), Ok(320_000_000));
        assert_eq!(sanitize_gpu_freq_hz("450", false, true), Ok(450_000_000));
        assert_eq!(sanitize_gpu_freq_hz("900", false, true), Ok(560_000_000));
        assert_eq!(sanitize_gpu_freq_hz("320000000", false, false), Ok(320_000_000));
        assert_eq!(sanitize_gpu_freq_hz("450000", false, false), Ok(450_000_000));
        assert!(sanitize_gpu_freq_hz("3", false, true).is_err());
        assert!(sanitize_gpu_freq_hz("560abc", false, true).is_err());
    }

    #[test]
    fn parses_qcom_core_ctl_and_kgsl_busy_formats() {
        let sample = "\
CPU0
\tFirst CPU: 0
\tBusy%: 10
\tActive CPUs: 4
CPU1
\tFirst CPU: 0
\tBusy%: 30
\tActive CPUs: 4
CPU4
\tFirst CPU: 4
\tBusy%: 50
\tActive CPUs: 2
CPU7
\tFirst CPU: 7
\tBusy%: 0
\tActive CPUs: 0
";
        assert_eq!(parse_qcom_core_ctl_load(sample, 0), Some(20));
        assert_eq!(parse_qcom_core_ctl_load(sample, 4), Some(50));
        assert_eq!(parse_qcom_core_ctl_load(sample, 7), Some(0));
        assert_eq!(parse_qcom_core_ctl_active(sample, 0), Some(4));
        assert_eq!(parse_qcom_core_ctl_active(sample, 4), Some(2));
        assert_eq!(parse_qcom_core_ctl_active(sample, 7), Some(0));
        assert_eq!(parse_gpu_busy_percent("51 %"), Some(51));
        assert_eq!(parse_gpu_busy_percent("0 %"), Some(0));
        assert_eq!(parse_gpu_busy_percent("150 %"), Some(100));
        assert_eq!(parse_gpu_busy_percent("bad"), None);
    }

    #[test]
    fn touch_boost_and_cpuset_and_path_traversal_validation() {
        assert_eq!(parse_touch_boost_value("enable 1"), Some(true));
        assert_eq!(parse_touch_boost_value("enable 0"), Some(false));
        assert_eq!(parse_touch_boost_value("1"), Some(true));
        assert_eq!(parse_touch_boost_value("0"), Some(false));
        assert_eq!(parse_touch_boost_value("garbage"), None);

        assert!(is_valid_cpuset_mask("0-3"));
        assert!(is_valid_cpuset_mask("0-3,4-6,7"));
        assert!(!is_valid_cpuset_mask("0-8"));
        assert!(!is_valid_cpuset_mask("4-2"));
        assert!(!is_valid_cpuset_mask(""));

        assert!(!UrccCore::is_safe_path("/sys/devices/../etc/passwd"));
        assert!(!UrccCore::is_safe_path("relative/path"));
        assert!(UrccCore::is_safe_path("/sys/class/kgsl/kgsl-3d0/devfreq/min_freq"));
    }

    #[test]
    fn thermal_throttle_writes_noop_quietly() {
        assert!(UrccCore::write_node(
            "/sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq",
            "500000"
        ));
        assert!(UrccCore::write_node("/sys/class/kgsl/kgsl-3d0/devfreq/max_freq", "180000000"));
        assert!(UrccCore::write_node("/sys/class/thermal/cooling_device0/cur_state", "3"));
        assert!(UrccCore::write_node("/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/max_freq", "762"));
        assert!(UrccCore::write_node("/sys/class/kgsl/kgsl-3d0/max_gpuclk", "180000000"));
        assert!(!UrccCore::write_node("/sys/devices/system/cpu/cpu4/online", "0"));
        assert!(has_control_chars("10\x01"));
        assert!(!has_control_chars("94\t94"));
        assert_eq!(snap_to_table(i64::MIN, POLICY0_OPPS), 300_000);
        assert_eq!(snap_to_table(i64::MAX, POLICY0_OPPS), 1_804_800);
        assert_eq!(UrccCore::apply(0x0101_00a0, "500000"), Ok(()));
        assert_eq!(UrccCore::apply(0x0101_1e60, "500000"), Ok(()));
        assert_eq!(UrccCore::apply(0x0101_03a0, "1"), Ok(()));
    }

    #[test]
    fn lease_manager_handles_stacking_reuse_baseline_and_auto_expiry() {
        let dir = std::env::temp_dir().join(format!("urcc_lease_test_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let p4 = dir.join("sys/devices/system/cpu/cpufreq/policy4");
        let p7 = dir.join("sys/devices/system/cpu/cpufreq/policy7");
        let c4 = dir.join("sys/devices/system/cpu/cpu4/core_ctl");
        let ddr = dir.join("sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw");
        std::fs::create_dir_all(&p4).unwrap();
        std::fs::create_dir_all(&p7).unwrap();
        std::fs::create_dir_all(&c4).unwrap();
        std::fs::create_dir_all(&ddr).unwrap();
        std::fs::write(p4.join("scaling_min_freq"), "691200\n").unwrap();
        std::fs::write(p4.join("scaling_max_freq"), "2400000\n").unwrap();
        std::fs::write(p7.join("scaling_min_freq"), "806400\n").unwrap();
        std::fs::write(p7.join("scaling_max_freq"), "2400000\n").unwrap();
        std::fs::write(c4.join("min_cpus"), "2\n").unwrap();
        std::fs::write(ddr.join("min_freq"), "762\n").unwrap();

        let mgr = LeaseManager::new(dir.to_string_lossy().to_string());
        let p4_node = "/sys/devices/system/cpu/cpufreq/policy4/scaling_min_freq".to_string();
        let p7_node = "/sys/devices/system/cpu/cpufreq/policy7/scaling_min_freq".to_string();
        let c4_node = "/sys/devices/system/cpu/cpu4/core_ctl/min_cpus".to_string();
        let ddr_node = "/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/min_freq".to_string();

        // Stacked leases + handle reuse
        mgr.record_lease(10, vec![LeaseEntry { node_path: p4_node.clone(), value: 1_900_800 }], 0);
        mgr.record_lease(11, vec![LeaseEntry { node_path: p4_node.clone(), value: 1_344_000 }], 0);
        assert_eq!(io::read_file(p4.join("scaling_min_freq")).unwrap(), "1900800");
        mgr.record_lease(10, vec![LeaseEntry { node_path: p7_node.clone(), value: 2_035_200 }], 0);
        assert_eq!(io::read_file(p4.join("scaling_min_freq")).unwrap(), "1344000");
        assert_eq!(io::read_file(p7.join("scaling_min_freq")).unwrap(), "2035200");
        mgr.release_lease(10);
        mgr.release_lease(11);
        assert_eq!(io::read_file(p4.join("scaling_min_freq")).unwrap(), "691200");
        assert_eq!(io::read_file(p7.join("scaling_min_freq")).unwrap(), "806400");

        // core_ctl gold baseline snapshot restores 2, not 0
        mgr.record_lease(12, vec![LeaseEntry { node_path: c4_node.clone(), value: 3 }], 0);
        assert_eq!(io::read_file(c4.join("min_cpus")).unwrap(), "3");
        mgr.release_lease(12);
        assert_eq!(io::read_file(c4.join("min_cpus")).unwrap(), "2");

        // Automatic timed expiry without manual purge
        mgr.record_lease(13, vec![LeaseEntry { node_path: ddr_node.clone(), value: 5161 }], 40);
        assert_eq!(io::read_file(ddr.join("min_freq")).unwrap(), "5161");
        std::thread::sleep(Duration::from_millis(100));
        assert_eq!(io::read_file(ddr.join("min_freq")).unwrap(), "762");
        assert_eq!(mgr.active_lease_count(), 0);

        drop(mgr);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn screen_off_tracks_rule_ctl_without_popen() {
        UrccCore::set_screen_off(true);
        assert_eq!(UrccCore::read(0x0106_0000), "1");
        UrccCore::set_screen_off(false);
        assert_eq!(UrccCore::read(0x0106_0000), "0");
        SCREEN_OFF_STATE.store(-1, Ordering::Relaxed);
    }
}
