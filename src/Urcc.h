// ColorOS 17 V1 OPlus URCC AIDL HAL implementation for Samsung Galaxy A52s 5G.
#ifndef OPLUS_URCC_URCC_H
#define OPLUS_URCC_URCC_H

#include <android/binder_ibinder.h>
#include <android/binder_process.h>
#include <android/binder_status.h>

#include <aidl/vendor/oplus/hardware/urcc/BnUrcc.h>
#include <aidl/vendor/oplus/hardware/urcc/IUrcc.h>
#include <aidl/vendor/oplus/hardware/urcc/IUrccCallback.h>
#include <aidl/vendor/oplus/hardware/urcc/UrccRequestData.h>
#include <aidl/vendor/oplus/hardware/urcc/UrccRequestParcel.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "UrccCore.h"

namespace aidl::vendor::oplus::hardware::urcc::impl::oplus {

class Urcc : public BnUrcc {
  public:
    explicit Urcc(std::string sysfs_root = "");
    ~Urcc() override;

    ::ndk::ScopedAStatus urccInit() override;
    ::ndk::ScopedAStatus urccResCtlRequest(
            const UrccRequestParcel& request,
            int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus urccResCtlRelease(int32_t handle,
                                           int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus urccResStateRequest(
            const UrccRequestParcel& request,
            std::vector<UrccRequestData>* _aidl_return) override;
    ::ndk::ScopedAStatus urccResListeningRegister(
            const UrccRequestParcel& request,
            const std::shared_ptr<IUrccCallback>& callback,
            int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus urccResListeningUnRegister(int32_t handle,
                                                    int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus urccPropertyGet(const std::string& key,
                                         std::string* _aidl_return) override;
    ::ndk::ScopedAStatus urccPropertySet(const std::string& key,
                                         const std::string& value,
                                         int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus urccThermalListeningRegister(
            const std::vector<int32_t>& types,
            const std::shared_ptr<IUrccCallback>& callback,
            int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus urccThermalListeningUnRegister(int32_t handle,
                                                        int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus uahNotifyExt(int32_t src, int32_t type,
                                      const std::vector<int32_t>& data,
                                      int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus setRelatedSysInfo(int32_t type,
                                           const std::vector<uint8_t>& info,
                                           int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus urccRuleCtl(int32_t type, int32_t rule,
                                     const std::vector<UrccRequestData>& data,
                                     int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus uahResCtlRequestBypass(
            const UrccRequestParcel& request) override;

  private:
    void fill_state(uint32_t id, UrccRequestData* out);
    void fill_node_state(int32_t res_id, const std::string& path, UrccRequestData* out);
    int apply_request(const std::vector<UrccRequestData>& data,
                      std::vector<LeaseEntry>* out_leases);
    int32_t allocate_handle();

    void ensure_res_sampler_locked();
    void ensure_thermal_sampler_locked();
    void res_sampler_loop();
    void thermal_sampler_loop();
    void sample_once(std::vector<UrccRequestData>* out);
    void sample_thermal_once(std::vector<UrccRequestData>* out);

    static bool is_allowed_vendor_prop(const std::string& key);

    UrccCore mCore;

    std::mutex mLock;
    std::condition_variable mCv;
    std::map<int32_t, std::shared_ptr<IUrccCallback>> mCallbacks;
    std::map<int32_t, std::shared_ptr<IUrccCallback>> mThermalCallbacks;
    std::map<std::string, std::string> mProperties;
    std::atomic<int32_t> mNextHandle{1};

    bool mRunning = true;
    bool mResSamplerStarted = false;
    bool mThermalSamplerStarted = false;
    std::thread mResSampler;
    std::thread mThermalSampler;
};

}  // namespace aidl::vendor::oplus::hardware::urcc::impl::oplus

#endif  // OPLUS_URCC_URCC_H
