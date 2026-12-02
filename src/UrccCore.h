// Native URCC resource core for Samsung Galaxy A52s 5G (SM7325 / Adreno 642L).
//
// The OnePlus resource ids come in two encodings:
//   library form   0x01010ba0  (mode in bits 24..27, module in bits 16..23)
//   framework form 0x10010ba0  (mode nibble in bits 28..31)
//
// normalize_id() folds both onto the library form so requests from either
// side resolve to the same resource.
#ifndef OPLUS_URCC_URCCCORE_H
#define OPLUS_URCC_URCCCORE_H

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aidl::vendor::oplus::hardware::urcc::impl::oplus {

enum class Kind {
    kRead,       // value is read from a sysfs/procfs node
    kWrite,      // control request writes a sysfs/procfs node
    kReadWrite,  // both read and write
    kDerived,    // value computed from verified A52s nodes or state
    kApplied,    // control request performs validated A52s tuning
};

struct UrccResource {
    uint32_t id;
    const char* name;
    int module;        // 1 cpu, 2 gpu, 3 mem, 5 thermal, 6 misc
    Kind kind;
    const char* path;    // set for kRead/kWrite/kReadWrite
    const char* action;  // set for kDerived/kApplied
};

struct LeaseEntry {
    std::string node_path;
    int64_t value = 0;
};

class UrccCore {
  public:
    explicit UrccCore(std::string sysfs_root = "");
    ~UrccCore();

    static uint32_t normalize_id(uint32_t id);

    // Current value of a resource, as a string (always non-empty; "-1" when
    // unknown or unreadable).
    std::string read(uint32_t id);

    // Applies a control request. Returns false and fills error on rejection
    // or write failure. Optional `out_lease` records a reversible floor boost
    // (cpufreq scaling_min_freq, kgsl min_freq, core_ctl min_cpus, ddr min_freq)
    // so Urcc::urccResCtlRelease can restore the baseline floor cleanly.
    bool apply(uint32_t id, const std::string& value, std::string* error,
               LeaseEntry* out_lease = nullptr);

    // Path-addressed requests (liboplus-uah-client.so urcc_resctl_request_by_path).
    // Only verified A52s SM7325 node families are writable; traversal (`..`) and
    // unknown paths are rejected.
    bool write_node(const std::string& path, const std::string& value,
                    std::string* error = nullptr, LeaseEntry* out_lease = nullptr);
    std::string read_node(const std::string& path);

    // Track/release reversible floor leases across active handles (max 128).
    void record_lease(int32_t handle, const std::vector<LeaseEntry>& entries, int64_t duration_ms);
    void release_lease(int32_t handle);
    void purge_expired_leases();
    size_t active_lease_count() const;

    // Rule-control state updates (e.g. RULE_CTRL_SCREEN_STATUS=1, RULE_CTRL_POWER_MODE=200).
    void set_screen_off(bool off);
    bool has_screen_state() const;
    void set_power_mode(int32_t mode);
    int32_t power_mode() const;

    // Thermal sensor read in milli-degrees Celsius (thermal_zone44 cpuss-0-usr).
    bool read_cpu_temp_millic(int64_t* out_mc) const;

    // Metadata helpers.
    const char* name_of(uint32_t id) const;
    std::string path_of(uint32_t id) const;
    static size_t resource_count();

    // Exposed pure helpers for unit tests & verification.
    static bool parse_strict_i64(const std::string& s, int64_t* out);
    static int64_t snap_to_table(int64_t target, const std::vector<int64_t>& table);
    static bool sanitize_cpufreq_write(const std::string& value, bool is_max,
                                       const std::vector<int64_t>& avail,
                                       int64_t* out_khz, std::string* error);
    static bool sanitize_gpu_freq_hz(const std::string& value, bool is_max,
                                     bool input_is_mhz, int64_t* out_hz,
                                     std::string* error);
    static bool sanitize_ddr_freq(const std::string& value,
                                  const std::vector<int64_t>& avail,
                                  int64_t* out_freq, std::string* error);
    static bool is_valid_cpuset_mask(const std::string& value);
    static bool parse_qcom_core_ctl_load(const std::string& global_state, int first_cpu,
                                         int64_t* out_percent);
    static bool parse_qcom_core_ctl_active(const std::string& global_state, int first_cpu,
                                           int64_t* out_active);
    static bool parse_gpu_busy_percent(const std::string& raw, int64_t* out_percent);
    static bool parse_touch_boost_value(const std::string& raw, int* out_enable);
    static bool is_safe_path(const std::string& path);
    static bool has_control_chars(const std::string& value);

  private:
    struct ActiveLease {
        std::vector<LeaseEntry> entries;
        int64_t expires_at_ms = 0;  // 0 = until explicit release
    };

    const UrccResource* find(uint32_t id) const;
    std::string full_path(const std::string& abs_path) const;
    bool read_file_raw(const std::string& abs_path, std::string* out) const;
    bool write_file_raw(const std::string& abs_path, const std::string& value) const;
    bool read_first_i64(const std::string& abs_path, int64_t* out) const;
    std::vector<int64_t> read_freq_table(const std::string& avail_path,
                                         const std::vector<int64_t>& fallback) const;
    std::string derive(const char* action) const;
    std::string read_screen_off_state() const;
    void recompute_floor_locked(const std::string& node_path);
    int64_t baseline_floor_for_node(const std::string& node_path) const;
    void ensure_lease_timer_locked();
    void lease_expiry_loop();
    static int64_t now_monotonic_ms();

    std::string mSysfsRoot;

    // Virtual / rule-controlled state (no nonexistent sysfs writes).
    std::atomic<int32_t> mScreenOff{-1};     // -1 unknown, 0 on, 1 off
    std::atomic<int32_t> mPowerMode{0};      // 0 = MODE_NORMAL
    std::atomic<int32_t> mBouncingEnable{0};
    std::atomic<int32_t> mFpsgoOnOff{0};

    mutable std::mutex mLeaseLock;
    std::condition_variable mLeaseCv;
    std::map<int32_t, ActiveLease> mLeases;
    std::map<std::string, int64_t> mBaselineFloors;
    bool mLeaseStop = false;
    bool mLeaseTimerStarted = false;
    std::thread mLeaseTimer;
};

}  // namespace aidl::vendor::oplus::hardware::urcc::impl::oplus

#endif  // OPLUS_URCC_URCCCORE_H
