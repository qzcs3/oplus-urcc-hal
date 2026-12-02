// Native URCC resource core for Samsung Galaxy A52s 5G (SM7325 / Adreno 642L).
//
// Hardware ground truth verified live on a52sxq (5.4.302-NovaKernel):
//   - CPU policy0 (0-3): 300000..1804800 kHz (9 OPPs)
//   - CPU policy4 (4-6): 691200..2400000 kHz (10 OPPs)
//   - CPU policy7 (7):   806400..2400000 kHz (10 OPPs)
//   - GPU Adreno642Lv1:  180000000 320000000 450000000 560000000 Hz (pwrlevels 0..3)
//   - DDR BW devfreq:    762 1720 2086 2597 2929 3879 5161 5931 6515 7980 8136
//   - core_ctl:          cpu{0,4,7}/core_ctl/{active_cpus,min_cpus,max_cpus,global_state}
//   - WALT sched:        /proc/sys/kernel/sched_{upmigrate,downmigrate,group_upmigrate,
//                        group_downmigrate,min_task_util_for_colocation,ravg_window_nr_ticks}
//   - cpu_boost:         /sys/devices/system/cpu/cpu_boost/sched_boost_on_input
//   - Thermal:           thermal_zone44 (cpuss-0-usr), cooling_device{0,1,2}
//   - Screen state:      urccRuleCtl(1, status) + DRM dpms / backlight actual_brightness
//
// Zero MediaTek paths, zero Transsion paths, zero popen()/dumpsys calls.

#include "UrccCore.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>
#include <sstream>
#include <utility>

namespace aidl::vendor::oplus::hardware::urcc::impl::oplus {
namespace {

constexpr size_t kMaxActiveLeases = 128;  // Matches donor 0x80 active cap.

// Verified live SM7325 OPP tables (sorted ascending for snapping).
const std::vector<int64_t> kPolicy0Opps = {
    300000, 691200, 806400, 940800, 1152000, 1324800, 1516800, 1651200, 1804800,
};
const std::vector<int64_t> kPolicy4Opps = {
    691200, 940800, 1228800, 1344000, 1516800, 1651200, 1900800, 2054400, 2131200, 2400000,
};
const std::vector<int64_t> kPolicy7Opps = {
    806400, 1056000, 1324800, 1516800, 1766400, 1862400, 2035200, 2208000, 2380800, 2400000,
};
// Verified live Adreno 642L frequencies (Hz).
const std::vector<int64_t> kAdreno642LHz = {
    180000000, 320000000, 450000000, 560000000,
};
// Verified live SM7325 DDR BW frequencies (soc:qcom,cpu-llcc-ddr-bw).
const std::vector<int64_t> kSm7325DdrBw = {
    762, 1720, 2086, 2597, 2929, 3879, 5161, 5931, 6515, 7980, 8136,
};
// Verified live SM7325 LLCC BW frequencies (soc:qcom,cpu-cpu-llcc-bw).
const std::vector<int64_t> kSm7325LlccBw = {
    2288, 4577, 7110, 9155, 12298, 14236, 16265,
};
// Verified live SM7325 UFS devfreq frequencies (1d84000.ufshc).
const std::vector<int64_t> kSm7325UfsHz = {
    75000000, 300000000,
};

constexpr const char* kCoreCtl[4] = {
    "/sys/devices/system/cpu/cpu0/core_ctl",
    "/sys/devices/system/cpu/cpu4/core_ctl",
    "/sys/devices/system/cpu/cpu7/core_ctl",
    "/sys/devices/system/cpu/cpu7/core_ctl",
};
constexpr int kClusterFirstCpu[4] = {0, 4, 7, 7};

constexpr const char* kKgslBusy = "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage";
constexpr const char* kKgslDevfreqMin = "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq";
constexpr const char* kKgslDevfreqMax = "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq";
constexpr const char* kCpuThermalTemp = "/sys/class/thermal/thermal_zone44/temp";
constexpr const char* kDrmDpms = "/sys/class/drm/card0-DSI-1/dpms";
constexpr const char* kBacklightActual = "/sys/class/backlight/panel0-backlight/actual_brightness";
constexpr const char* kSchedUpmigrate = "/proc/sys/kernel/sched_upmigrate";
constexpr const char* kSchedDownmigrate = "/proc/sys/kernel/sched_downmigrate";
constexpr const char* kSchedColocation = "/proc/sys/kernel/sched_min_task_util_for_colocation";
constexpr const char* kSchedWindowTicks = "/proc/sys/kernel/sched_ravg_window_nr_ticks";
constexpr const char* kCpuBoostTouch = "/sys/devices/system/cpu/cpu_boost/sched_boost_on_input";

// Verified A52s SM7325 writable node families for path-addressed UAH requests.
// Narrowed to core_ctl/ under cpu{0,4,7} so CPU hotplug `online` can never be touched.
constexpr const char* kWritablePrefixes[] = {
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
};

std::string trim_ws(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' ||
                                s[start] == '\n' || s[start] == '\r')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' ||
                           s[end - 1] == '\n' || s[end - 1] == '\r')) {
        --end;
    }
    return s.substr(start, end - start);
}

bool ends_with(const std::string& s, const char* suffix) {
    const size_t slen = std::strlen(suffix);
    return s.size() >= slen && s.compare(s.size() - slen, slen, suffix) == 0;
}

bool starts_with(const std::string& s, const char* prefix) {
    const size_t plen = std::strlen(prefix);
    return s.size() >= plen && s.compare(0, plen, prefix) == 0;
}

bool is_thermal_throttle_node(const std::string& path) {
    // Thermal HAL owns ceiling throttling; never let URCC lock CPU/GPU/devfreq
    // max_freq or write directly to kernel thermal/cooling nodes.
    return starts_with(path, "/sys/class/thermal/") ||
           ends_with(path, "/scaling_max_freq") ||
           ends_with(path, "/devfreq/max_freq") ||
           (starts_with(path, "/sys/class/devfreq/") && ends_with(path, "/max_freq")) ||
           path == "/sys/class/kgsl/kgsl-3d0/max_gpuclk" ||
           ends_with(path, "/thermal_up_thres");
}

bool is_reversible_floor_node(const std::string& path) {
    return (starts_with(path, "/sys/devices/system/cpu/cpufreq/") &&
            ends_with(path, "/scaling_min_freq")) ||
           path == kKgslDevfreqMin ||
           (starts_with(path, "/sys/class/devfreq/") && ends_with(path, "/min_freq")) ||
           (starts_with(path, "/sys/devices/system/cpu/cpu") &&
            ends_with(path, "/core_ctl/min_cpus"));
}

const std::vector<int64_t>& fallback_opps_for_devfreq(const std::string& path) {
    if (path == "/sys/class/devfreq/3d00000.qcom,kgsl-3d0/min_freq" ||
        starts_with(path, "/sys/class/devfreq/kgsl-busmon/")) {
        return kAdreno642LHz;
    }
    if (starts_with(path, "/sys/class/devfreq/soc:qcom,cpu-cpu-llcc-bw/")) {
        return kSm7325LlccBw;
    }
    if (starts_with(path, "/sys/class/devfreq/1d84000.ufshc/")) {
        return kSm7325UfsHz;
    }
    return kSm7325DdrBw;
}

int64_t clamp_to_max_opp(int64_t target, int64_t cur_max, const std::vector<int64_t>& avail) {
    if (cur_max <= 0 || target <= cur_max) {
        return target;
    }
    int64_t best = avail.empty() ? cur_max : avail.front();
    bool found = false;
    for (int64_t v : avail) {
        if (v <= cur_max && (!found || v > best)) {
            best = v;
            found = true;
        }
    }
    return found ? best : cur_max;
}

const std::vector<int64_t>& fallback_opps_for_policy(const std::string& policy_dir) {
    if (ends_with(policy_dir, "/policy0")) return kPolicy0Opps;
    if (ends_with(policy_dir, "/policy4")) return kPolicy4Opps;
    if (ends_with(policy_dir, "/policy7")) return kPolicy7Opps;
    return kPolicy0Opps;
}

bool core_ctl_bounds_for_path(const std::string& path, int64_t* min_v, int64_t* max_v,
                              int64_t* stock_default = nullptr) {
    if (starts_with(path, "/sys/devices/system/cpu/cpu0/core_ctl/")) {
        *min_v = 1;  // Never allow isolating/offlining all silver cores.
        *max_v = 4;
        if (stock_default) *stock_default = 1;
        return true;
    }
    if (starts_with(path, "/sys/devices/system/cpu/cpu4/core_ctl/")) {
        *min_v = 0;
        *max_v = 3;
        if (stock_default) *stock_default = 2;  // Verified live A52s SM7325 stock baseline.
        return true;
    }
    if (starts_with(path, "/sys/devices/system/cpu/cpu7/core_ctl/")) {
        *min_v = 0;
        *max_v = 1;
        if (stock_default) *stock_default = 0;
        return true;
    }
    return false;
}

}  // namespace

#include "UrccResourceTable.inc"

// --- Static helpers ---------------------------------------------------------

uint32_t UrccCore::normalize_id(uint32_t id) {
    return (id & 0x0fffffffu) | (((id >> 28) & 0xfu) << 24);
}

size_t UrccCore::resource_count() {
    return kUrccResourceCount;
}

bool UrccCore::is_safe_path(const std::string& path) {
    if (path.empty() || path[0] != '/') {
        return false;
    }
    if (path.find('\0') != std::string::npos) {
        return false;
    }
    // Reject any ".." path segment or backslash.
    if (path.find('\\') != std::string::npos) {
        return false;
    }
    size_t pos = 0;
    while (pos < path.size()) {
        size_t next = path.find('/', pos);
        if (next == std::string::npos) {
            next = path.size();
        }
        if (next - pos == 2 && path[pos] == '.' && path[pos + 1] == '.') {
            return false;
        }
        pos = next + 1;
    }
    return true;
}

bool UrccCore::has_control_chars(const std::string& value) {
    for (unsigned char c : value) {
        if ((c < 0x20 && c != '\t') || c == 0x7f) {
            return true;
        }
    }
    return false;
}

bool UrccCore::parse_strict_i64(const std::string& s, int64_t* out) {
    std::string t = trim_ws(s);
    if (t.empty()) {
        return false;
    }
    errno = 0;
    char* end = nullptr;
    long long v = std::strtoll(t.c_str(), &end, 10);
    if (errno == ERANGE || end == t.c_str() || *end != '\0') {
        return false;
    }
    *out = static_cast<int64_t>(v);
    return true;
}

int64_t UrccCore::snap_to_table(int64_t target, const std::vector<int64_t>& table) {
    if (table.empty()) {
        return target;
    }
    auto abs_diff = [](int64_t a, int64_t b) -> uint64_t {
        return (a >= b) ? (static_cast<uint64_t>(a) - static_cast<uint64_t>(b))
                        : (static_cast<uint64_t>(b) - static_cast<uint64_t>(a));
    };
    int64_t best = table.front();
    uint64_t best_diff = abs_diff(target, best);
    for (int64_t v : table) {
        const uint64_t diff = abs_diff(target, v);
        if (diff < best_diff || (diff == best_diff && v > best)) {
            best = v;
            best_diff = diff;
        }
    }
    return best;
}

bool UrccCore::sanitize_cpufreq_write(const std::string& value, bool is_max,
                                      const std::vector<int64_t>& avail,
                                      int64_t* out_khz, std::string* error) {
    int64_t raw = 0;
    if (!parse_strict_i64(value, &raw)) {
        if (error) *error = "invalid cpufreq value: " + value;
        return false;
    }
    if (avail.empty()) {
        if (error) *error = "empty cpufreq OPP table";
        return false;
    }
    const int64_t min_freq = *std::min_element(avail.begin(), avail.end());
    const int64_t max_freq = *std::max_element(avail.begin(), avail.end());
    if (raw <= 0) {
        *out_khz = is_max ? max_freq : min_freq;
        return true;
    }
    if (raw <= 100) {
        if (error) *error = "ignoring non-kHz cpufreq level: " + std::to_string(raw);
        return false;
    }
    int64_t khz = raw;
    if (raw <= 10000) {
        khz = raw * 1000;
    }
    if (khz < min_freq) khz = min_freq;
    if (khz > max_freq) khz = max_freq;
    *out_khz = snap_to_table(khz, avail);
    return true;
}

bool UrccCore::sanitize_gpu_freq_hz(const std::string& value, bool is_max,
                                    bool input_is_mhz, int64_t* out_hz,
                                    std::string* error) {
    int64_t raw = 0;
    if (!parse_strict_i64(value, &raw)) {
        if (error) *error = "invalid GPU freq value: " + value;
        return false;
    }
    if (raw <= 0) {
        *out_hz = is_max ? kAdreno642LHz.back() : kAdreno642LHz.front();
        return true;
    }
    if (raw <= 100) {
        if (error) *error = "ignoring non-frequency GPU level: " + std::to_string(raw);
        return false;
    }
    int64_t hz = raw;
    if (input_is_mhz && raw <= 10000) {
        hz = raw * 1000000LL;
    } else if (!input_is_mhz && raw <= 10000) {
        // MHz passed to Hz node (e.g. 450 -> 450000000).
        hz = raw * 1000000LL;
    } else if (raw <= 10000000) {
        // kHz passed (e.g. 450000 -> 450000000).
        hz = raw * 1000LL;
    }
    if (hz < kAdreno642LHz.front()) hz = kAdreno642LHz.front();
    if (hz > kAdreno642LHz.back()) hz = kAdreno642LHz.back();
    *out_hz = snap_to_table(hz, kAdreno642LHz);
    return true;
}

bool UrccCore::sanitize_ddr_freq(const std::string& value,
                                 const std::vector<int64_t>& avail,
                                 int64_t* out_freq, std::string* error) {
    int64_t raw = 0;
    if (!parse_strict_i64(value, &raw)) {
        if (error) *error = "invalid devfreq value: " + value;
        return false;
    }
    if (avail.empty()) {
        if (error) *error = "empty devfreq OPP table";
        return false;
    }
    const int64_t min_f = *std::min_element(avail.begin(), avail.end());
    const int64_t max_f = *std::max_element(avail.begin(), avail.end());
    if (raw <= 0) {
        *out_freq = min_f;
        return true;
    }
    if (raw < min_f) raw = min_f;
    if (raw > max_f) raw = max_f;
    *out_freq = snap_to_table(raw, avail);
    return true;
}

bool UrccCore::is_valid_cpuset_mask(const std::string& value) {
    std::string t = trim_ws(value);
    if (t.empty() || t.size() > 32) {
        return false;
    }
    size_t i = 0;
    while (i < t.size()) {
        size_t comma = t.find(',', i);
        if (comma == std::string::npos) comma = t.size();
        std::string tok = t.substr(i, comma - i);
        if (tok.empty()) return false;
        size_t dash = tok.find('-');
        if (dash == std::string::npos) {
            int64_t cpu = -1;
            if (!parse_strict_i64(tok, &cpu) || cpu < 0 || cpu > 7) {
                return false;
            }
        } else {
            if (tok.find('-', dash + 1) != std::string::npos) return false;
            int64_t a = -1, b = -1;
            if (!parse_strict_i64(tok.substr(0, dash), &a) ||
                !parse_strict_i64(tok.substr(dash + 1), &b) ||
                a < 0 || b > 7 || a > b) {
                return false;
            }
        }
        i = comma + 1;
    }
    return true;
}

bool UrccCore::parse_qcom_core_ctl_load(const std::string& global_state, int first_cpu,
                                        int64_t* out_percent) {
    // Parse Qualcomm SM7325 core_ctl/global_state per-CPU blocks:
    //   CPU4
    //       CPU: 4
    //       ...
    //       First CPU: 4
    //       Busy%: 12
    int cur_first_cpu = -1;
    int64_t sum = 0;
    int count = 0;
    std::istringstream iss(global_state);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trim_ws(line);
        if (starts_with(t, "CPU") && t.size() >= 4 && std::isdigit(static_cast<unsigned char>(t[3]))) {
            cur_first_cpu = -1;
            continue;
        }
        if (starts_with(t, "First CPU:")) {
            int64_t v = -1;
            if (parse_strict_i64(t.substr(10), &v)) {
                cur_first_cpu = static_cast<int>(v);
            }
            continue;
        }
        if (cur_first_cpu == first_cpu && starts_with(t, "Busy%:")) {
            int64_t busy = 0;
            if (parse_strict_i64(t.substr(6), &busy)) {
                if (busy < 0) busy = 0;
                if (busy > 100) busy = 100;
                sum += busy;
                ++count;
            }
        }
    }
    if (count == 0) {
        return false;
    }
    *out_percent = sum / count;
    return true;
}

bool UrccCore::parse_qcom_core_ctl_active(const std::string& global_state, int first_cpu,
                                          int64_t* out_active) {
    int cur_first_cpu = -1;
    std::istringstream iss(global_state);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trim_ws(line);
        if (starts_with(t, "CPU") && t.size() >= 4 && std::isdigit(static_cast<unsigned char>(t[3]))) {
            cur_first_cpu = -1;
            continue;
        }
        if (starts_with(t, "First CPU:")) {
            int64_t v = -1;
            if (parse_strict_i64(t.substr(10), &v)) {
                cur_first_cpu = static_cast<int>(v);
            }
            continue;
        }
        if (cur_first_cpu == first_cpu && starts_with(t, "Active CPUs:")) {
            int64_t active = 0;
            if (parse_strict_i64(t.substr(12), &active)) {
                *out_active = active;
                return true;
            }
        }
    }
    return false;
}

bool UrccCore::parse_gpu_busy_percent(const std::string& raw, int64_t* out_percent) {
    // Live A52s KGSL returns e.g. "51 %" or " 0 %".
    std::string t = trim_ws(raw);
    if (t.empty()) {
        return false;
    }
    if (!t.empty() && t.back() == '%') {
        t.pop_back();
        t = trim_ws(t);
    }
    int64_t v = 0;
    if (!parse_strict_i64(t, &v)) {
        return false;
    }
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    *out_percent = v;
    return true;
}

bool UrccCore::parse_touch_boost_value(const std::string& raw, int* out_enable) {
    std::string t = trim_ws(raw);
    if (t.empty()) {
        return false;
    }
    if (starts_with(t, "enable ")) {
        t = trim_ws(t.substr(7));
    }
    int64_t v = 0;
    if (!parse_strict_i64(t, &v)) {
        return false;
    }
    *out_enable = (v != 0) ? 1 : 0;
    return true;
}

int64_t UrccCore::now_monotonic_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// --- UrccCore instance ------------------------------------------------------

UrccCore::UrccCore(std::string sysfs_root) : mSysfsRoot(std::move(sysfs_root)) {}

UrccCore::~UrccCore() {
    {
        std::lock_guard<std::mutex> guard(mLeaseLock);
        mLeaseStop = true;
    }
    mLeaseCv.notify_all();
    if (mLeaseTimer.joinable()) {
        mLeaseTimer.join();
    }
}

const UrccResource* UrccCore::find(uint32_t id) const {
    const uint32_t key = normalize_id(id);
    for (size_t i = 0; i < kUrccResourceCount; ++i) {
        if (kUrccResources[i].id == key) {
            return &kUrccResources[i];
        }
    }
    return nullptr;
}

std::string UrccCore::full_path(const std::string& abs_path) const {
    if (mSysfsRoot.empty()) {
        return abs_path;
    }
    return mSysfsRoot + abs_path;
}

bool UrccCore::read_file_raw(const std::string& abs_path, std::string* out) const {
    if (!is_safe_path(abs_path)) {
        return false;
    }
    std::string target = full_path(abs_path);
    int fd = -1;
    do {
        fd = open(target.c_str(), O_RDONLY | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return false;
    }
    char buf[8192];
    ssize_t total = 0;
    while (total < static_cast<ssize_t>(sizeof(buf) - 1)) {
        ssize_t n = ::read(fd, buf + total, sizeof(buf) - 1 - static_cast<size_t>(total));
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) break;
        total += n;
    }
    close(fd);
    if (total <= 0) {
        return false;
    }
    buf[total] = '\0';
    out->assign(buf, static_cast<size_t>(total));
    while (!out->empty() && (out->back() == '\n' || out->back() == '\r')) {
        out->pop_back();
    }
    return true;
}

bool UrccCore::write_file_raw(const std::string& abs_path, const std::string& value) const {
    if (!is_safe_path(abs_path)) {
        return false;
    }
    std::string target = full_path(abs_path);
    int fd = -1;
    do {
        fd = open(target.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0 && errno == EINVAL) {
        do {
            fd = open(target.c_str(), O_WRONLY | O_CLOEXEC);
        } while (fd < 0 && errno == EINTR);
    }
    if (fd < 0) {
        return false;
    }
    size_t offset = 0;
    while (offset < value.size()) {
        ssize_t n = ::write(fd, value.data() + offset, value.size() - offset);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) {
            close(fd);
            return false;
        }
        offset += static_cast<size_t>(n);
    }
    close(fd);
    return true;
}

bool UrccCore::read_first_i64(const std::string& abs_path, int64_t* out) const {
    std::string text;
    if (!read_file_raw(abs_path, &text)) {
        return false;
    }
    std::istringstream iss(text);
    std::string tok;
    if (!(iss >> tok)) {
        return false;
    }
    return parse_strict_i64(tok, out);
}

std::vector<int64_t> UrccCore::read_freq_table(const std::string& avail_path,
                                               const std::vector<int64_t>& fallback) const {
    std::string text;
    if (!read_file_raw(avail_path, &text)) {
        return fallback;
    }
    std::vector<int64_t> freqs;
    std::istringstream iss(text);
    std::string tok;
    while (iss >> tok) {
        int64_t v = 0;
        if (parse_strict_i64(tok, &v) && v > 0) {
            freqs.push_back(v);
        }
    }
    if (freqs.empty()) {
        return fallback;
    }
    std::sort(freqs.begin(), freqs.end());
    freqs.erase(std::unique(freqs.begin(), freqs.end()), freqs.end());
    return freqs;
}

const char* UrccCore::name_of(uint32_t id) const {
    const UrccResource* r = find(id);
    return r != nullptr ? r->name : "";
}

std::string UrccCore::path_of(uint32_t id) const {
    const UrccResource* r = find(id);
    if (r == nullptr || r->path == nullptr) {
        return "0";
    }
    return r->path;
}

std::string UrccCore::read_node(const std::string& path) {
    if (!is_safe_path(path)) {
        return "-1";
    }
    if (path == kKgslBusy) {
        std::string raw;
        int64_t pct = 0;
        if (read_file_raw(path, &raw) && parse_gpu_busy_percent(raw, &pct)) {
            return std::to_string(pct);
        }
        return "-1";
    }
    std::string value;
    if (!read_file_raw(path, &value)) {
        return "-1";
    }
    return value;
}

bool UrccCore::write_node(const std::string& path, const std::string& value,
                          std::string* error, LeaseEntry* out_lease) {
    if (!is_safe_path(path)) {
        if (error) *error = "unsafe path";
        return false;
    }
    bool allowed = false;
    for (const char* prefix : kWritablePrefixes) {
        if (starts_with(path, prefix)) {
            allowed = true;
            break;
        }
    }
    if (!allowed) {
        if (error) *error = "disallowed path: " + path;
        return false;
    }

    // Thermal HAL owns throttling ceilings — accept quietly as no-op.
    if (is_thermal_throttle_node(path)) {
        return true;
    }

    // 1. CPU scaling_min_freq: snap strictly to verified SM7325 OPPs.
    if (starts_with(path, "/sys/devices/system/cpu/cpufreq/") &&
        ends_with(path, "/scaling_min_freq")) {
        const size_t slash = path.rfind('/');
        const std::string dir = path.substr(0, slash);
        const auto avail = read_freq_table(dir + "/scaling_available_frequencies",
                                           fallback_opps_for_policy(dir));
        int64_t khz = 0;
        if (!sanitize_cpufreq_write(value, false, avail, &khz, error)) {
            return false;
        }
        // Clamp against current scaling_max_freq so kernel never returns EINVAL.
        int64_t cur_max = 0;
        if (read_first_i64(dir + "/scaling_max_freq", &cur_max) && cur_max > 0) {
            khz = clamp_to_max_opp(khz, cur_max, avail);
        }
        if (out_lease) {
            // Defer sysfs write to record_lease() so concurrent higher leases
            // never experience a transient dip or double sysfs write.
            out_lease->node_path = path;
            out_lease->value = khz;
            return true;
        }
        if (!write_file_raw(path, std::to_string(khz))) {
            if (error) *error = "write failed: " + path;
            return false;
        }
        return true;
    }

    // 2. GPU KGSL devfreq min_freq (Adreno 642L strictly 180/320/450/560 MHz).
    if (path == kKgslDevfreqMin || path == "/sys/class/devfreq/3d00000.qcom,kgsl-3d0/min_freq") {
        int64_t hz = 0;
        if (!sanitize_gpu_freq_hz(value, false, false, &hz, error)) {
            return false;
        }
        if (out_lease) {
            out_lease->node_path = path;
            out_lease->value = hz;
            return true;
        }
        if (!write_file_raw(path, std::to_string(hz))) {
            if (error) *error = "write failed: " + path;
            return false;
        }
        return true;
    }

    // 3. GPU KGSL pwrlevels (strictly 0..3).
    if (path == "/sys/class/kgsl/kgsl-3d0/min_pwrlevel" ||
        path == "/sys/class/kgsl/kgsl-3d0/max_pwrlevel" ||
        path == "/sys/class/kgsl/kgsl-3d0/default_pwrlevel") {
        int64_t lvl = 0;
        if (!parse_strict_i64(value, &lvl)) {
            if (error) *error = "invalid kgsl pwrlevel: " + value;
            return false;
        }
        if (lvl < 0) lvl = 0;
        if (lvl > 3) lvl = 3;
        if (!write_file_raw(path, std::to_string(lvl))) {
            if (error) *error = "write failed: " + path;
            return false;
        }
        return true;
    }

    // 4. QCOM devfreq min_freq (DDR BW / LLCC BW / kgsl-busmon / ufshc).
    if (starts_with(path, "/sys/class/devfreq/") && ends_with(path, "/min_freq")) {
        const size_t slash = path.rfind('/');
        const std::string dir = path.substr(0, slash);
        const auto avail = read_freq_table(dir + "/available_frequencies",
                                           fallback_opps_for_devfreq(path));
        int64_t freq = 0;
        if (!sanitize_ddr_freq(value, avail, &freq, error)) {
            return false;
        }
        if (out_lease) {
            out_lease->node_path = path;
            out_lease->value = freq;
            return true;
        }
        if (!write_file_raw(path, std::to_string(freq))) {
            if (error) *error = "write failed: " + path;
            return false;
        }
        return true;
    }

    // 5. core_ctl min_cpus / max_cpus (clamped strictly per SM7325 cluster).
    if (ends_with(path, "/core_ctl/min_cpus") || ends_with(path, "/core_ctl/max_cpus")) {
        int64_t min_v = 0, max_v = 0;
        if (!core_ctl_bounds_for_path(path, &min_v, &max_v)) {
            if (error) *error = "unsupported core_ctl cluster: " + path;
            return false;
        }
        int64_t raw = 0;
        if (!parse_strict_i64(value, &raw)) {
            if (error) *error = "invalid core_ctl value: " + value;
            return false;
        }
        const bool is_max = ends_with(path, "/max_cpus");
        if (raw < 0) {
            raw = is_max ? max_v : min_v;
        } else {
            if (raw < min_v) raw = min_v;
            if (raw > max_v) raw = max_v;
        }
        if (out_lease && !is_max) {
            out_lease->node_path = path;
            out_lease->value = raw;
            return true;
        }
        if (!write_file_raw(path, std::to_string(raw))) {
            if (error) *error = "write failed: " + path;
            return false;
        }
        return true;
    }

    // 6. cpusets: strictly validate CPU mask 0-7.
    if (starts_with(path, "/dev/cpuset/") && ends_with(path, "/cpus")) {
        std::string trimmed = trim_ws(value);
        if (!is_valid_cpuset_mask(trimmed)) {
            if (error) *error = "invalid cpuset mask: " + value;
            return false;
        }
        if (!write_file_raw(path, trimmed)) {
            if (error) *error = "write failed: " + path;
            return false;
        }
        return true;
    }

    // 7. WALT group upmigrate/downmigrate (clamped 1..100).
    if (path == "/proc/sys/kernel/sched_group_upmigrate" ||
        path == "/proc/sys/kernel/sched_group_downmigrate") {
        int64_t v = 0;
        if (!parse_strict_i64(value, &v)) {
            if (error) *error = "invalid sched_group migrate: " + value;
            return false;
        }
        if (v <= 0) {
            v = (path == "/proc/sys/kernel/sched_group_upmigrate") ? 100 : 85;
        } else {
            if (v < 1) v = 1;
            if (v > 100) v = 100;
        }
        if (!write_file_raw(path, std::to_string(v))) {
            if (error) *error = "write failed: " + path;
            return false;
        }
        return true;
    }

    // 8. Generic validated write within allowed prefixes (reject control chars).
    std::string trimmed = trim_ws(value);
    if (trimmed.empty() || has_control_chars(trimmed)) {
        if (error) *error = "empty or control-char write value";
        return false;
    }
    if (!write_file_raw(path, trimmed)) {
        if (error) *error = "write failed: " + path;
        return false;
    }
    return true;
}

std::string UrccCore::read(uint32_t id) {
    const UrccResource* r = find(id);
    if (r == nullptr) {
        return "-1";
    }
    switch (r->kind) {
        case Kind::kRead:
        case Kind::kReadWrite:
        case Kind::kWrite: {
            if (r->path == nullptr) {
                break;
            }
            std::string value;
            if (!read_file_raw(r->path, &value)) {
                return "-1";
            }
            return value;
        }
        case Kind::kDerived:
        case Kind::kApplied:
            break;
    }
    return derive(r->action);
}

std::string UrccCore::read_screen_off_state() const {
    const int32_t tracked = mScreenOff.load(std::memory_order_relaxed);
    if (tracked == 0 || tracked == 1) {
        return tracked == 1 ? "1" : "0";
    }
    // Live kernel fallback (zero popen / zero dumpsys):
    // 1. /sys/class/drm/card0-DSI-1/dpms ("On" / "Off")
    std::string dpms;
    if (read_file_raw(kDrmDpms, &dpms)) {
        dpms = trim_ws(dpms);
        if (dpms == "Off" || dpms == "Suspend" || dpms == "Standby") {
            return "1";
        }
        if (dpms == "On") {
            return "0";
        }
    }
    // 2. /sys/class/backlight/panel0-backlight/actual_brightness (0 = off, >0 = on)
    int64_t bright = 0;
    if (read_first_i64(kBacklightActual, &bright)) {
        return (bright <= 0) ? "1" : "0";
    }
    return "-1";
}

std::string UrccCore::derive(const char* action) const {
    if (action == nullptr) {
        return "-1";
    }
    std::string what(action);

    if (what == "cluster_active_0" || what == "cluster_active_1" ||
        what == "cluster_active_2" || what == "cluster_active_3") {
        const int idx = what.back() - '0';
        int64_t active = 0;
        // Direct SM7325 core_ctl/active_cpus node first.
        if (read_first_i64(std::string(kCoreCtl[idx]) + "/active_cpus", &active)) {
            return std::to_string(active);
        }
        // Fallback: parse global_state strictly by First CPU.
        std::string state;
        if (read_file_raw(std::string(kCoreCtl[idx]) + "/global_state", &state) &&
            parse_qcom_core_ctl_active(state, kClusterFirstCpu[idx], &active)) {
            return std::to_string(active);
        }
        return "-1";
    }

    if (what == "cluster_load_0" || what == "cluster_load_1" ||
        what == "cluster_load_2" || what == "cluster_load_3") {
        const int idx = what.back() - '0';
        std::string state;
        int64_t load = 0;
        if (read_file_raw(std::string(kCoreCtl[0]) + "/global_state", &state) &&
            parse_qcom_core_ctl_load(state, kClusterFirstCpu[idx], &load)) {
            return std::to_string(load);
        }
        return "-1";
    }

    if (what == "core_ctl_busy_up_0" || what == "core_ctl_busy_up_1" ||
        what == "core_ctl_busy_up_2") {
        const int idx = what.back() - '0';
        int64_t v = 0;
        if (read_first_i64(std::string(kCoreCtl[idx]) + "/busy_up_thres", &v)) {
            return std::to_string(v);
        }
        return "-1";
    }

    if (what == "gpu_busy") {
        std::string raw;
        int64_t pct = 0;
        if (read_file_raw(kKgslBusy, &raw) && parse_gpu_busy_percent(raw, &pct)) {
            return std::to_string(pct);
        }
        return "-1";
    }

    if (what == "gpu_min_mhz" || what == "gpu_max_mhz") {
        const char* node = (what == "gpu_min_mhz") ? kKgslDevfreqMin : kKgslDevfreqMax;
        int64_t hz = 0;
        if (!read_first_i64(node, &hz) || hz <= 0) {
            return "-1";
        }
        return std::to_string(hz / 1000000LL);
    }

    if (what == "sched_upmigrate") {
        int64_t v = 0;
        return read_first_i64(kSchedUpmigrate, &v) ? std::to_string(v) : "-1";
    }
    if (what == "sched_downmigrate") {
        int64_t v = 0;
        return read_first_i64(kSchedDownmigrate, &v) ? std::to_string(v) : "-1";
    }
    if (what == "colocation") {
        int64_t v = 0;
        return read_first_i64(kSchedColocation, &v) ? std::to_string(v) : "-1";
    }
    if (what == "window_ticks") {
        int64_t v = 0;
        return read_first_i64(kSchedWindowTicks, &v) ? std::to_string(v) : "-1";
    }
    if (what == "touch_boost") {
        int64_t v = 0;
        return read_first_i64(kCpuBoostTouch, &v) ? std::to_string(v) : "-1";
    }
    if (what == "screen_off") {
        return read_screen_off_state();
    }
    if (what == "bouncing_enable") {
        return std::to_string(mBouncingEnable.load(std::memory_order_relaxed));
    }
    if (what == "fpsgo_onoff") {
        return std::to_string(mFpsgoOnOff.load(std::memory_order_relaxed));
    }
    if (what == "virtual_zero") {
        return "0";
    }
    if (what == "thermal_cdev_weight") {
        // SM7325 thermal_zone44 (cpuss-0-usr) has no cdev0_weight sysfs node.
        return "-1";
    }

    return "-1";
}

bool UrccCore::apply(uint32_t id, const std::string& value, std::string* error,
                     LeaseEntry* out_lease) {
    const UrccResource* r = find(id);
    if (r == nullptr) {
        if (error) *error = "unknown resource";
        return false;
    }

    if ((r->kind == Kind::kReadWrite || r->kind == Kind::kWrite) && r->path != nullptr) {
        return write_node(r->path, value, error, out_lease);
    }
    if (r->kind == Kind::kRead) {
        if (error) *error = std::string("read-only resource: ") + r->name;
        return false;
    }

    if (r->action == nullptr) {
        if (error) *error = std::string("no action for ") + r->name;
        return false;
    }
    std::string what(r->action);

    if (what == "gpu_min_mhz") {
        int64_t hz = 0;
        if (!sanitize_gpu_freq_hz(value, false, true, &hz, error)) {
            return false;
        }
        if (out_lease) {
            out_lease->node_path = kKgslDevfreqMin;
            out_lease->value = hz;
            return true;
        }
        if (!write_file_raw(kKgslDevfreqMin, std::to_string(hz))) {
            if (error) *error = std::string("write failed: ") + kKgslDevfreqMin;
            return false;
        }
        return true;
    }

    if (what == "gpu_max_mhz") {
        // Thermal HAL owns GPU ceiling; validate syntax but no-op safely.
        int64_t hz = 0;
        if (!sanitize_gpu_freq_hz(value, true, true, &hz, error)) {
            return false;
        }
        return true;
    }

    if (what == "sched_upmigrate" || what == "sched_downmigrate") {
        const char* path = (what == "sched_upmigrate") ? kSchedUpmigrate : kSchedDownmigrate;
        std::string t = trim_ws(value);
        int64_t a = 0, b = 0;
        std::istringstream iss(t);
        std::string s1, s2, extra;
        if (!(iss >> s1)) {
            if (error) *error = "empty migrate value";
            return false;
        }
        if (!parse_strict_i64(s1, &a)) {
            if (error) *error = "invalid migrate value: " + value;
            return false;
        }
        if (iss >> s2) {
            if (!parse_strict_i64(s2, &b) || (iss >> extra)) {
                if (error) *error = "invalid migrate pair: " + value;
                return false;
            }
        } else {
            b = a;
        }
        if (a <= 0 || b <= 0) {
            // Release sentinel restores verified SM7325 defaults.
            if (what == "sched_upmigrate") {
                a = 94; b = 94;
            } else {
                a = 65; b = 85;
            }
        } else {
            a = std::clamp<int64_t>(a, 1, 100);
            b = std::clamp<int64_t>(b, 1, 100);
        }
        std::string payload = std::to_string(a) + " " + std::to_string(b);
        if (!write_file_raw(path, payload)) {
            if (error) *error = std::string("write failed: ") + path;
            return false;
        }
        return true;
    }

    if (what == "colocation") {
        int64_t v = 0;
        if (!parse_strict_i64(value, &v)) {
            if (error) *error = "invalid colocation value: " + value;
            return false;
        }
        if (v <= 0) {
            v = 35;  // Verified live SM7325 default.
        } else {
            v = std::clamp<int64_t>(v, 1, 1024);
        }
        if (!write_file_raw(kSchedColocation, std::to_string(v))) {
            if (error) *error = std::string("write failed: ") + kSchedColocation;
            return false;
        }
        return true;
    }

    if (what == "window_ticks") {
        int64_t v = 0;
        if (!parse_strict_i64(value, &v)) {
            if (error) *error = "invalid window_ticks value: " + value;
            return false;
        }
        if (v <= 0) {
            v = 4;  // Verified live SM7325 default.
        } else {
            v = std::clamp<int64_t>(v, 1, 8);
        }
        if (!write_file_raw(kSchedWindowTicks, std::to_string(v))) {
            if (error) *error = std::string("write failed: ") + kSchedWindowTicks;
            return false;
        }
        return true;
    }

    if (what == "touch_boost") {
        int enable = 0;
        if (!parse_touch_boost_value(value, &enable)) {
            if (error) *error = "invalid touch_boost value: " + value;
            return false;
        }
        if (!write_file_raw(kCpuBoostTouch, enable ? "1" : "0")) {
            if (error) *error = std::string("write failed: ") + kCpuBoostTouch;
            return false;
        }
        return true;
    }

    if (what == "bouncing_enable") {
        int64_t v = 0;
        if (!parse_strict_i64(value, &v)) {
            if (error) *error = "invalid bouncing_enable value: " + value;
            return false;
        }
        mBouncingEnable.store(v > 0 ? 1 : 0, std::memory_order_relaxed);
        return true;
    }

    if (what == "fpsgo_onoff") {
        int64_t v = 0;
        if (parse_strict_i64(value, &v)) {
            mFpsgoOnOff.store(v != 0 ? 1 : 0, std::memory_order_relaxed);
        } else {
            std::string t = trim_ws(value);
            mFpsgoOnOff.store(t == "force on" ? 1 : 0, std::memory_order_relaxed);
        }
        return true;
    }

    if (starts_with(what, "core_ctl_busy_up_")) {
        // Thermal boost ceiling — safe no-op (thermal HAL owns ceilings).
        return true;
    }

    if (error) *error = std::string("unhandled action for ") + r->name;
    return false;
}

// --- Lease management & release restoration ---------------------------------

int64_t UrccCore::baseline_floor_for_node(const std::string& node_path) const {
    auto it = mBaselineFloors.find(node_path);
    if (it != mBaselineFloors.end()) {
        return it->second;
    }
    if (starts_with(node_path, "/sys/devices/system/cpu/cpufreq/") &&
        ends_with(node_path, "/scaling_min_freq")) {
        const size_t slash = node_path.rfind('/');
        const std::string dir = node_path.substr(0, slash);
        const auto avail = read_freq_table(dir + "/scaling_available_frequencies",
                                           fallback_opps_for_policy(dir));
        return avail.empty() ? 300000 : avail.front();
    }
    if (node_path == kKgslDevfreqMin ||
        node_path == "/sys/class/devfreq/3d00000.qcom,kgsl-3d0/min_freq") {
        return kAdreno642LHz.front();
    }
    if (starts_with(node_path, "/sys/class/devfreq/") && ends_with(node_path, "/min_freq")) {
        const size_t slash = node_path.rfind('/');
        const std::string dir = node_path.substr(0, slash);
        const auto avail = read_freq_table(dir + "/available_frequencies",
                                           fallback_opps_for_devfreq(node_path));
        return avail.empty() ? kSm7325DdrBw.front() : avail.front();
    }
    if (ends_with(node_path, "/core_ctl/min_cpus")) {
        int64_t min_v = 0, max_v = 0, stock_def = 0;
        if (core_ctl_bounds_for_path(node_path, &min_v, &max_v, &stock_def)) {
            // Snapshot live kernel baseline on first touch (e.g. A52s cpu4=2)
            // so releasing a boost never drops below stock core_ctl configuration.
            int64_t cur = 0;
            if (read_first_i64(node_path, &cur)) {
                return std::clamp<int64_t>(cur, min_v, max_v);
            }
            return stock_def;
        }
    }
    return 0;
}

void UrccCore::recompute_floor_locked(const std::string& node_path) {
    if (!is_reversible_floor_node(node_path)) {
        return;
    }
    int64_t target = baseline_floor_for_node(node_path);
    for (const auto& [h, lease] : mLeases) {
        (void)h;
        for (const auto& entry : lease.entries) {
            if (entry.node_path == node_path && entry.value > target) {
                target = entry.value;
            }
        }
    }
    // Never write a scaling_min_freq higher than current scaling_max_freq (Thermal HAL ceiling).
    if (starts_with(node_path, "/sys/devices/system/cpu/cpufreq/") &&
        ends_with(node_path, "/scaling_min_freq")) {
        const size_t slash = node_path.rfind('/');
        const std::string dir = node_path.substr(0, slash);
        int64_t cur_max = 0;
        if (read_first_i64(dir + "/scaling_max_freq", &cur_max) && cur_max > 0 && target > cur_max) {
            const auto avail = read_freq_table(dir + "/scaling_available_frequencies",
                                               fallback_opps_for_policy(dir));
            target = clamp_to_max_opp(target, cur_max, avail);
        }
    }
    write_file_raw(node_path, std::to_string(target));
}

void UrccCore::ensure_lease_timer_locked() {
    if (!mLeaseTimerStarted && !mLeaseStop) {
        mLeaseTimerStarted = true;
        mLeaseTimer = std::thread([this]() { this->lease_expiry_loop(); });
    }
}

void UrccCore::lease_expiry_loop() {
    std::unique_lock<std::mutex> lk(mLeaseLock);
    while (!mLeaseStop) {
        int64_t earliest = 0;
        for (const auto& [h, lease] : mLeases) {
            (void)h;
            if (lease.expires_at_ms > 0 && (earliest == 0 || lease.expires_at_ms < earliest)) {
                earliest = lease.expires_at_ms;
            }
        }
        if (earliest == 0) {
            mLeaseCv.wait(lk, [this]() {
                if (mLeaseStop) return true;
                for (const auto& [h, lease] : mLeases) {
                    (void)h;
                    if (lease.expires_at_ms > 0) return true;
                }
                return false;
            });
            continue;
        }
        const int64_t now = now_monotonic_ms();
        if (earliest > now) {
            mLeaseCv.wait_for(lk, std::chrono::milliseconds(earliest - now));
            if (mLeaseStop) break;
        }
        const int64_t cur = now_monotonic_ms();
        std::set<std::string> affected;
        for (auto it = mLeases.begin(); it != mLeases.end();) {
            if (it->second.expires_at_ms > 0 && it->second.expires_at_ms <= cur) {
                for (const auto& e : it->second.entries) affected.insert(e.node_path);
                it = mLeases.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& node : affected) {
            recompute_floor_locked(node);
        }
    }
}

void UrccCore::record_lease(int32_t handle, const std::vector<LeaseEntry>& entries,
                            int64_t duration_ms) {
    if (handle <= 0) {
        return;
    }
    bool notify_timer = false;
    {
        std::lock_guard<std::mutex> guard(mLeaseLock);
        const int64_t now = now_monotonic_ms();

        // Evict expired leases first.
        std::set<std::string> touched_nodes;
        for (auto it = mLeases.begin(); it != mLeases.end();) {
            if (it->second.expires_at_ms > 0 && it->second.expires_at_ms <= now) {
                for (const auto& e : it->second.entries) touched_nodes.insert(e.node_path);
                it = mLeases.erase(it);
            } else {
                ++it;
            }
        }

        // If reusing an existing handle, ensure all previously leased nodes are
        // recomputed so replaced/dropped nodes cannot stay sticky.
        auto existing = mLeases.find(handle);
        if (existing != mLeases.end()) {
            for (const auto& e : existing->second.entries) {
                touched_nodes.insert(e.node_path);
            }
            if (entries.empty()) {
                mLeases.erase(existing);
                for (const auto& node : touched_nodes) {
                    recompute_floor_locked(node);
                }
                return;
            }
        } else if (entries.empty()) {
            return;
        } else if (mLeases.size() >= kMaxActiveLeases) {
            // Bound total active leases to donor cap (128).
            auto oldest = mLeases.begin();
            for (const auto& e : oldest->second.entries) touched_nodes.insert(e.node_path);
            mLeases.erase(oldest);
        }

        // Snapshot baseline floor on first touch of each reversible node.
        ActiveLease lease;
        lease.expires_at_ms = (duration_ms > 0) ? (now + duration_ms) : 0;
        for (const auto& e : entries) {
            if (!is_reversible_floor_node(e.node_path)) continue;
            if (mBaselineFloors.find(e.node_path) == mBaselineFloors.end()) {
                mBaselineFloors[e.node_path] = baseline_floor_for_node(e.node_path);
            }
            lease.entries.push_back(e);
            touched_nodes.insert(e.node_path);
        }

        if (!lease.entries.empty()) {
            if (lease.expires_at_ms > 0) {
                ensure_lease_timer_locked();
                notify_timer = true;
            }
            mLeases[handle] = std::move(lease);
        } else {
            mLeases.erase(handle);
        }
        for (const auto& node : touched_nodes) {
            recompute_floor_locked(node);
        }
    }
    if (notify_timer) {
        mLeaseCv.notify_one();
    }
}

void UrccCore::release_lease(int32_t handle) {
    std::lock_guard<std::mutex> guard(mLeaseLock);
    auto it = mLeases.find(handle);
    if (it == mLeases.end()) {
        return;
    }
    std::set<std::string> affected;
    for (const auto& e : it->second.entries) {
        affected.insert(e.node_path);
    }
    mLeases.erase(it);
    for (const auto& node : affected) {
        recompute_floor_locked(node);
    }
}

void UrccCore::purge_expired_leases() {
    std::lock_guard<std::mutex> guard(mLeaseLock);
    const int64_t now = now_monotonic_ms();
    std::set<std::string> affected;
    for (auto it = mLeases.begin(); it != mLeases.end();) {
        if (it->second.expires_at_ms > 0 && it->second.expires_at_ms <= now) {
            for (const auto& e : it->second.entries) affected.insert(e.node_path);
            it = mLeases.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& node : affected) {
        recompute_floor_locked(node);
    }
}

size_t UrccCore::active_lease_count() const {
    std::lock_guard<std::mutex> guard(mLeaseLock);
    return mLeases.size();
}

void UrccCore::set_screen_off(bool off) {
    mScreenOff.store(off ? 1 : 0, std::memory_order_relaxed);
}

bool UrccCore::has_screen_state() const {
    return mScreenOff.load(std::memory_order_relaxed) != -1;
}

void UrccCore::set_power_mode(int32_t mode) {
    mPowerMode.store(mode, std::memory_order_relaxed);
}

int32_t UrccCore::power_mode() const {
    return mPowerMode.load(std::memory_order_relaxed);
}

bool UrccCore::read_cpu_temp_millic(int64_t* out_mc) const {
    return read_first_i64(kCpuThermalTemp, out_mc);
}

}  // namespace aidl::vendor::oplus::hardware::urcc::impl::oplus
