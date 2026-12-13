// ColorOS 17 V1 OPlus URCC AIDL HAL method implementations for A52s 5G (SM7325).
//
// Wire-format invariants verified against ColorOS 17 donor
// vendor.oplus.hardware.urcc-V1-ndk.so + liboplus-uah-client.so + liburcccore.so:
//   * Binder status is always OK; failures are returned via out parameters.
//   * Every returned UrccRequestData has non-null, std::stoi-safe res_Value
//     and res_Path ("0"), preventing std::bad_optional_access / std::invalid_argument
//     aborts in liboplus-uah-client.so inside system_server.
//   * Special ColorOS 17 urccResStateRequest request.type codes:
//       0x0b (11): UahGetHistory
//       0x0d (13): UahGetPMStatus (active power mode)
//       0x0f (15): UahGetPowerConsis
//       0x10 (16): Uah_fetch_dataset
//       0x11 (17): UahGetFeatureStatus
//   * Background sampler threads are started lazily on first callback registration
//     and perform zero sysfs reads when subscriber maps are empty.

#include "Urcc.h"
#include "debug_log.h"

#include <android/log.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

#include <chrono>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace aidl::vendor::oplus::hardware::urcc::impl::oplus {
namespace {

constexpr const char* kLogTag = "UrccFramework-halservice";

// ColorOS 17 UAH request.type codes verified from liburcccore.so + liboplus-uah-client.so.
constexpr int32_t kReqTypeGetHistory = 0x0b;
constexpr int32_t kReqTypeGetPmStatus = 0x0d;
constexpr int32_t kReqTypeGetPowerConsis = 0x0f;
constexpr int32_t kReqTypeFetchDataset = 0x10;
constexpr int32_t kReqTypeGetFeatureStatus = 0x11;

// ColorOS 17 urccRuleCtl rule IDs verified from UAHAdaptHelper.java.
constexpr int32_t kRuleCtrlScreenStatus = 1;
constexpr int32_t kRuleCtrlPowerMode = 200;

// Telemetry resource IDs polled for performance gauge callbacks.
constexpr uint32_t kGpuBusy = 0x01020220u;
constexpr uint32_t kCpuLoadSilver = 0x010108a0u;
constexpr uint32_t kCpuLoadGold = 0x010108b0u;
constexpr uint32_t kCpuLoadPrime = 0x010108c0u;

// Thermal resource IDs pushed on >= 1 degC temperature change.
constexpr uint32_t kThermalSampleIds[] = {
    0x01051fe0u, 0x01051ff0u, 0x01051fd0u,
    0x01050030u, 0x01050050u, 0x01050040u,
};

constexpr int kResSampleIntervalMs = 500;
constexpr int kThermalSampleIntervalMs = 1000;
constexpr size_t kMaxCachedProperties = 128;
constexpr const char* kNoValue = "-1";

void log_info(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void log_info(const char* fmt, ...) {
    if (!urcc_debug::debug_enabled()) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    __android_log_vprint(ANDROID_LOG_INFO, kLogTag, fmt, args);
    va_end(args);
}

void set_non_null_value(const std::string& raw, const std::string& base_desc,
                        UrccRequestData* out) {
    // Donor liburcccore.so::urccResStateRequest returns the raw sysfs string in
    // non-null res_Value (UahMutiResStateRequest/UahResStateRequest read res_Value
    // as std::string; only special types 0x0d/0x0f/0x11 call std::stoi() and have
    // dedicated numeric handlers below).
    out->res_Value = raw.empty() ? std::string(kNoValue) : raw;
    out->res_Path = std::string("0");
    out->desc = base_desc;
}

}  // namespace

Urcc::Urcc(std::string sysfs_root) : mCore(std::move(sysfs_root)) {
    log_info("Urcc HAL AIDL Service initialized (A52s SM7325).");
}

Urcc::~Urcc() {
    {
        std::lock_guard<std::mutex> guard(mLock);
        mRunning = false;
    }
    mCv.notify_all();
    if (mResSampler.joinable()) {
        mResSampler.join();
    }
    if (mThermalSampler.joinable()) {
        mThermalSampler.join();
    }
}

int32_t Urcc::allocate_handle() {
    int32_t h = mNextHandle.fetch_add(1, std::memory_order_relaxed);
    if (h <= 0) {
        mNextHandle.store(1, std::memory_order_relaxed);
        h = mNextHandle.fetch_add(1, std::memory_order_relaxed);
    }
    return h;
}

bool Urcc::is_allowed_vendor_prop(const std::string& key) {
    static constexpr const char* kPrefixes[] = {
        "vendor.urcc.",
        "vendor.oplus.urcc.",
        "persist.vendor.urcc.",
        "persist.vendor.oplus.urcc.",
        "ro.vendor.oplus.urcc.",
    };
    for (const char* p : kPrefixes) {
        const size_t len = std::strlen(p);
        if (key.size() > len && key.compare(0, len, p) == 0) {
            return true;
        }
    }
    return false;
}

void Urcc::fill_state(uint32_t id, UrccRequestData* out) {
    out->res_Id = static_cast<int32_t>(id);
    out->event_Id = 0;
    const std::string raw = mCore.read(id);
    set_non_null_value(raw, mCore.name_of(id), out);
}

void Urcc::fill_node_state(int32_t res_id, const std::string& path, UrccRequestData* out) {
    out->res_Id = res_id;
    out->event_Id = 0;
    const std::string raw = mCore.read_node(path);
    set_non_null_value(raw, path, out);
}

int Urcc::apply_request(const std::vector<UrccRequestData>& data,
                        std::vector<LeaseEntry>* out_leases) {
    int applied = 0;
    for (const UrccRequestData& item : data) {
        const std::string val = item.res_Value.value_or("");
        const std::string path = item.res_Path.value_or("");
        log_info("urcc ctl: id=0x%x path=%s value=%s",
                 item.res_Id, path.c_str(), val.c_str());
        if (val.empty()) {
            continue;
        }
        LeaseEntry lease;
        std::string error;
        if (!path.empty() && path[0] == '/') {
            if (mCore.write_node(path, val, &error, &lease)) {
                ++applied;
                if (out_leases && !lease.node_path.empty()) {
                    out_leases->push_back(std::move(lease));
                }
            } else {
                log_info("urcc write %s rejected: %s", path.c_str(), error.c_str());
            }
            continue;
        }
        if (mCore.apply(static_cast<uint32_t>(item.res_Id), val, &error, &lease)) {
            ++applied;
            if (out_leases && !lease.node_path.empty()) {
                out_leases->push_back(std::move(lease));
            }
        } else {
            log_info("urcc apply 0x%x (%s) skipped: %s",
                     item.res_Id, mCore.name_of(static_cast<uint32_t>(item.res_Id)),
                     error.c_str());
        }
    }
    return applied;
}

void Urcc::sample_once(std::vector<UrccRequestData>* out) {
    out->clear();
    out->reserve(4);
    const uint32_t ids[4] = {kGpuBusy, kCpuLoadSilver, kCpuLoadGold, kCpuLoadPrime};
    for (uint32_t id : ids) {
        UrccRequestData item;
        fill_state(id, &item);
        out->push_back(std::move(item));
    }
}

void Urcc::sample_thermal_once(std::vector<UrccRequestData>* out) {
    out->clear();
    out->reserve(sizeof(kThermalSampleIds) / sizeof(kThermalSampleIds[0]));
    for (uint32_t id : kThermalSampleIds) {
        UrccRequestData item;
        fill_state(id, &item);
        out->push_back(std::move(item));
    }
}

void Urcc::ensure_res_sampler_locked() {
    if (!mResSamplerStarted) {
        mResSamplerStarted = true;
        mResSampler = std::thread([this]() { this->res_sampler_loop(); });
    }
}

void Urcc::ensure_thermal_sampler_locked() {
    if (!mThermalSamplerStarted) {
        mThermalSamplerStarted = true;
        mThermalSampler = std::thread([this]() { this->thermal_sampler_loop(); });
    }
}

void Urcc::res_sampler_loop() {
    std::vector<UrccRequestData> sample;
    while (true) {
        std::vector<std::pair<int32_t, std::shared_ptr<IUrccCallback>>> targets;
        {
            std::unique_lock<std::mutex> lk(mLock);
            mCv.wait_for(lk, std::chrono::milliseconds(kResSampleIntervalMs),
                         [this]() { return !mRunning; });
            if (!mRunning) {
                break;
            }
            if (mCallbacks.empty()) {
                continue;
            }
            for (const auto& kv : mCallbacks) {
                if (kv.second != nullptr) {
                    targets.push_back(kv);
                }
            }
        }
        if (targets.empty()) {
            continue;
        }
        sample_once(&sample);
        std::vector<int32_t> dead;
        for (const auto& [handle, cb] : targets) {
            auto st = cb->onCallback(sample);
            if (!st.isOk() && st.getStatus() == STATUS_DEAD_OBJECT) {
                dead.push_back(handle);
            }
        }
        if (!dead.empty()) {
            std::lock_guard<std::mutex> guard(mLock);
            for (int32_t h : dead) {
                mCallbacks.erase(h);
            }
        }
    }
}

void Urcc::thermal_sampler_loop() {
    std::vector<UrccRequestData> sample;
    bool has_last = false;
    int64_t last_temp_mc = 0;
    while (true) {
        std::vector<std::pair<int32_t, std::shared_ptr<IUrccCallback>>> targets;
        {
            std::unique_lock<std::mutex> lk(mLock);
            mCv.wait_for(lk, std::chrono::milliseconds(kThermalSampleIntervalMs),
                         [this]() { return !mRunning; });
            if (!mRunning) {
                break;
            }
            if (mThermalCallbacks.empty()) {
                continue;
            }
            for (const auto& kv : mThermalCallbacks) {
                if (kv.second != nullptr) {
                    targets.push_back(kv);
                }
            }
        }
        if (targets.empty()) {
            continue;
        }
        int64_t temp_mc = 0;
        if (!mCore.read_cpu_temp_millic(&temp_mc)) {
            continue;
        }
        if (has_last && std::llabs(temp_mc - last_temp_mc) < 1000) {
            continue;
        }
        has_last = true;
        last_temp_mc = temp_mc;

        sample_thermal_once(&sample);
        std::vector<int32_t> dead;
        for (const auto& [handle, cb] : targets) {
            auto st = cb->onCallback(sample);
            if (!st.isOk() && st.getStatus() == STATUS_DEAD_OBJECT) {
                dead.push_back(handle);
            }
        }
        if (!dead.empty()) {
            std::lock_guard<std::mutex> guard(mLock);
            for (int32_t h : dead) {
                mThermalCallbacks.erase(h);
            }
        }
    }
}

// --- AIDL IUrcc methods (1..14) ---------------------------------------------

::ndk::ScopedAStatus Urcc::urccInit() {
    log_info("Urcc::urccInit called");
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccResCtlRequest(const UrccRequestParcel& request,
                                             int32_t* _aidl_return) {
    mCore.purge_expired_leases();
    const int32_t handle = (request.handle > 0) ? request.handle : allocate_handle();
    std::vector<LeaseEntry> leases;
    apply_request(request.mUrccRequestData, &leases);
    if (!leases.empty() || request.handle > 0) {
        const int64_t duration = (request.duration == 0x7fffffff) ? 0 : request.duration;
        mCore.record_lease(handle, leases, duration);
    }
    *_aidl_return = handle;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccResCtlRelease(int32_t handle, int32_t* _aidl_return) {
    // Donor liburcccore.so::urccResCtlRelease only releases resource leases,
    // never callback listeners (which have urccResListeningUnRegister).
    mCore.release_lease(handle);
    *_aidl_return = 0;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccResStateRequest(const UrccRequestParcel& request,
                                               std::vector<UrccRequestData>* _aidl_return) {
    _aidl_return->clear();

    // Handle ColorOS 17 special UAH query types (verified from liburcccore.so).
    if (request.type == kReqTypeGetFeatureStatus) {
        if (request.mUrccRequestData.empty()) {
            UrccRequestData r;
            r.res_Id = 0;
            r.event_Id = 0;
            r.res_Value = std::string("0");
            r.res_Path = std::string("0");
            r.desc = std::string("feature_status");
            _aidl_return->push_back(std::move(r));
        } else {
            for (const auto& item : request.mUrccRequestData) {
                UrccRequestData r;
                r.res_Id = item.res_Id;
                r.event_Id = 0;
                r.res_Value = std::string("0");
                r.res_Path = std::string("0");
                r.desc = std::string("feature_status");
                _aidl_return->push_back(std::move(r));
            }
        }
        return ::ndk::ScopedAStatus::ok();
    }

    if (request.type == kReqTypeGetPmStatus) {
        const int32_t active_mode = mCore.power_mode();
        const int32_t queried_mode = request.mUrccRequestData.empty()
                                         ? 0
                                         : request.mUrccRequestData.front().res_Id;
        UrccRequestData r;
        r.res_Id = queried_mode;
        r.event_Id = 0;
        r.res_Value = std::string(queried_mode == active_mode ? "1" : "0");
        r.res_Path = std::string("0");
        r.desc = std::string("power_mode");
        _aidl_return->push_back(std::move(r));
        return ::ndk::ScopedAStatus::ok();
    }

    if (request.type == kReqTypeGetPowerConsis) {
        UrccRequestData r;
        r.res_Id = 0x01011670;
        r.event_Id = 0;
        r.res_Value = std::string("0");
        r.res_Path = std::string("0");
        r.desc = std::string("power_consis");
        _aidl_return->push_back(std::move(r));
        return ::ndk::ScopedAStatus::ok();
    }

    if (request.type == kReqTypeFetchDataset) {
        // Donor liburcccore.so::urccResStateRequest returns the accumulated
        // reported-data ring buffer for Uah_fetch_dataset (0x10). Returning an
        // empty vector makes liboplus-uah-client.so log
        // "E/[UAH_CLIENT]: failed to get resource value" and fail the pull, so
        // answer with a live telemetry snapshot instead.
        sample_once(_aidl_return);
        return ::ndk::ScopedAStatus::ok();
    }

    if (request.type == kReqTypeGetHistory) {
        return ::ndk::ScopedAStatus::ok();
    }

    // Standard resource state query (by path or resource ID).
    for (const UrccRequestData& item : request.mUrccRequestData) {
        const std::string path = item.res_Path.value_or("");
        log_info("urcc state: id=0x%x path=%s", item.res_Id, path.c_str());
        UrccRequestData result;
        if (!path.empty() && path[0] == '/') {
            fill_node_state(item.res_Id, path, &result);
        } else {
            fill_state(static_cast<uint32_t>(item.res_Id), &result);
        }
        _aidl_return->push_back(std::move(result));
    }

    if (_aidl_return->empty()) {
        sample_once(_aidl_return);
    }
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccResListeningRegister(
        const UrccRequestParcel& request,
        const std::shared_ptr<IUrccCallback>& callback,
        int32_t* _aidl_return) {
    // ColorOS 17 clients pass the callback as the 2nd AIDL parameter (falling
    // back to request.urccCallback if only the parcel field was populated).
    std::shared_ptr<IUrccCallback> effective = callback ? callback : request.urccCallback;
    if (effective == nullptr) {
        *_aidl_return = -1;
        return ::ndk::ScopedAStatus::ok();
    }
    const int32_t handle = allocate_handle();
    {
        std::lock_guard<std::mutex> guard(mLock);
        mCallbacks[handle] = std::move(effective);
        ensure_res_sampler_locked();
    }
    *_aidl_return = handle;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccResListeningUnRegister(int32_t handle,
                                                      int32_t* _aidl_return) {
    {
        std::lock_guard<std::mutex> guard(mLock);
        mCallbacks.erase(handle);
    }
    *_aidl_return = 0;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccPropertyGet(const std::string& key,
                                           std::string* _aidl_return) {
#if defined(__ANDROID__)
    if (is_allowed_vendor_prop(key)) {
        char buf[PROP_VALUE_MAX] = {};
        if (__system_property_get(key.c_str(), buf) > 0) {
            _aidl_return->assign(buf);
            return ::ndk::ScopedAStatus::ok();
        }
    }
#endif
    std::lock_guard<std::mutex> guard(mLock);
    auto it = mProperties.find(key);
    if (it != mProperties.end()) {
        _aidl_return->assign(it->second);
    } else {
        _aidl_return->clear();
    }
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccPropertySet(const std::string& key,
                                           const std::string& value,
                                           int32_t* _aidl_return) {
    if (key.empty() || key.size() > 96 || value.size() > 92) {
        *_aidl_return = -1;
        return ::ndk::ScopedAStatus::ok();
    }
    {
        std::lock_guard<std::mutex> guard(mLock);
        if (mProperties.find(key) == mProperties.end() &&
            mProperties.size() >= kMaxCachedProperties) {
            mProperties.erase(mProperties.begin());
        }
        mProperties[key] = value;
    }
#if defined(__ANDROID__)
    if (is_allowed_vendor_prop(key)) {
        __system_property_set(key.c_str(), value.c_str());
    }
#endif
    *_aidl_return = 0;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccThermalListeningRegister(
        const std::vector<int32_t>& types,
        const std::shared_ptr<IUrccCallback>& callback,
        int32_t* _aidl_return) {
    (void)types;
    if (callback == nullptr) {
        *_aidl_return = -1;
        return ::ndk::ScopedAStatus::ok();
    }
    const int32_t handle = allocate_handle();
    {
        std::lock_guard<std::mutex> guard(mLock);
        mThermalCallbacks[handle] = callback;
        ensure_thermal_sampler_locked();
    }
    *_aidl_return = handle;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccThermalListeningUnRegister(int32_t handle,
                                                         int32_t* _aidl_return) {
    {
        std::lock_guard<std::mutex> guard(mLock);
        mThermalCallbacks.erase(handle);
    }
    *_aidl_return = 0;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::uahNotifyExt(int32_t src, int32_t type,
                                        const std::vector<int32_t>& data,
                                        int32_t* _aidl_return) {
    // Verified in donor vendor.oplus.hardware.urcc-service (0x1055bc): pure no-op returning 0.
    // Screen status updates arrive exclusively via urccRuleCtl(type=1, rule=status).
    (void)src;
    (void)type;
    (void)data;
    *_aidl_return = 0;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::setRelatedSysInfo(int32_t type,
                                             const std::vector<uint8_t>& info,
                                             int32_t* _aidl_return) {
    (void)type;
    (void)info;
    *_aidl_return = 0;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::urccRuleCtl(int32_t type, int32_t rule,
                                       const std::vector<UrccRequestData>& data,
                                       int32_t* _aidl_return) {
    if (type == kRuleCtrlScreenStatus) {
        // Verified from logcat-v8.log: ruleId:1 status:1 (screen ON) / status:0 (screen OFF).
        mCore.set_screen_off(rule == 0);
    } else if (type == kRuleCtrlPowerMode) {
        // Verified from UAHAdaptHelper.java: ruleId:200 state=POWERMODE ordinal.
        mCore.set_power_mode(rule);
    }
    apply_request(data, nullptr);
    *_aidl_return = 0;
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Urcc::uahResCtlRequestBypass(const UrccRequestParcel& request) {
    mCore.purge_expired_leases();
    std::vector<LeaseEntry> leases;
    apply_request(request.mUrccRequestData, &leases);
    if (!leases.empty() || request.handle > 0) {
        const int32_t handle = (request.handle > 0) ? request.handle : allocate_handle();
        int64_t duration = (request.duration == 0x7fffffff) ? 0 : request.duration;
        // Oneway callers with no handle cannot call urccResCtlRelease; bound
        // missing duration so fire-and-forget boosts never stay permanently pinned.
        if (request.handle <= 0 && duration <= 0) {
            duration = 5000;
        }
        mCore.record_lease(handle, leases, duration);
    }
    return ::ndk::ScopedAStatus::ok();
}

}  // namespace aidl::vendor::oplus::hardware::urcc::impl::oplus
