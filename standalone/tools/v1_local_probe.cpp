// On-device ARM64 local Binder probe for ColorOS 17 V1 OPlus URCC HAL.
//
// Instantiates Urcc in-process via BnUrcc -> AIBinder -> BpUrcc (through real
// libbinder_ndk NDK marshaling + @VintfStability + oneway callbacks) and
// exercises all 14 IUrcc transactions + live A52s SM7325 sysfs reads without
// disturbing system services or modifying permanent kernel ceilings.
#include "Urcc.h"

#include <aidl/vendor/oplus/hardware/urcc/BnUrccCallback.h>
#include <aidl/vendor/oplus/hardware/urcc/IUrcc.h>
#include <android/binder_process.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

using aidl::vendor::oplus::hardware::urcc::BnUrccCallback;
using aidl::vendor::oplus::hardware::urcc::IUrcc;
using aidl::vendor::oplus::hardware::urcc::IUrccCallback;
using aidl::vendor::oplus::hardware::urcc::UrccRequestData;
using aidl::vendor::oplus::hardware::urcc::UrccRequestParcel;
using aidl::vendor::oplus::hardware::urcc::impl::oplus::Urcc;

namespace {

int gPass = 0;
int gFail = 0;

void expect(bool cond, const char* name) {
    if (cond) {
        ++gPass;
        std::cout << "PASS  " << name << "\n";
    } else {
        ++gFail;
        std::cout << "FAIL  " << name << "\n";
    }
}

class TestCallback : public BnUrccCallback {
  public:
    ::ndk::ScopedAStatus onCallback(const std::vector<UrccRequestData>& data) override {
        mCount.fetch_add(1, std::memory_order_relaxed);
        mLastSize.store(static_cast<int>(data.size()), std::memory_order_relaxed);
        return ::ndk::ScopedAStatus::ok();
    }
    int count() const { return mCount.load(std::memory_order_relaxed); }
    int last_size() const { return mLastSize.load(std::memory_order_relaxed); }

  private:
    std::atomic<int> mCount{0};
    std::atomic<int> mLastSize{0};
};

bool is_stoi_safe(const std::optional<std::string>& s) {
    if (!s.has_value() || s->empty()) return false;
    char* end = nullptr;
    std::strtoll(s->c_str(), &end, 10);
    return end != s->c_str() && *end == '\0';
}

}  // namespace

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();

    auto impl = ndk::SharedRefBase::make<Urcc>();
    auto binder = impl->asBinder();
    auto proxy = IUrcc::fromBinder(binder);
    expect(proxy != nullptr, "IUrcc::fromBinder succeeds");
    if (!proxy) return 1;

    // 1. Version & ColorOS 17 V1 hash
    int32_t ver = 0;
    std::string hash;
    expect(proxy->getInterfaceVersion(&ver).isOk() && ver == 1, "getInterfaceVersion == 1");
    expect(proxy->getInterfaceHash(&hash).isOk() &&
           hash == "cae43655eaf0af39cbb6d273c5e2206eebe33a10",
           "getInterfaceHash == cae43655...");

    // 2. urccInit
    expect(proxy->urccInit().isOk(), "urccInit OK");

    // 3. ColorOS 17 special urccResStateRequest types (0x11, 0x0d, 0x0f, 0x10, 0x0b)
    {
        UrccRequestParcel req;
        req.type = 0x11;  // UahGetFeatureStatus
        UrccRequestData d;
        d.res_Id = 5;
        req.mUrccRequestData.push_back(d);
        std::vector<UrccRequestData> out;
        expect(proxy->urccResStateRequest(req, &out).isOk() && out.size() == 1 &&
               is_stoi_safe(out[0].res_Value) && *out[0].res_Value == "0",
               "type=0x11 UahGetFeatureStatus returns stoi-safe 0");
    }
    {
        int32_t rc = -1;
        expect(proxy->urccRuleCtl(200, 2, {}, &rc).isOk() && rc == 0,
               "urccRuleCtl(200, MODE_HIGH_PERFORMANCE=2) OK");
        UrccRequestParcel req;
        req.type = 0x0d;  // UahGetPMStatus
        UrccRequestData d;
        d.res_Id = 2;
        req.mUrccRequestData.push_back(d);
        std::vector<UrccRequestData> out;
        expect(proxy->urccResStateRequest(req, &out).isOk() && out.size() == 1 &&
               out[0].res_Value.has_value() && *out[0].res_Value == "1",
               "type=0x0d UahGetPMStatus(2) == 1");
        proxy->urccRuleCtl(200, 0, {}, &rc);  // Restore MODE_NORMAL
    }
    {
        UrccRequestParcel req;
        req.type = 0x0f;  // UahGetPowerConsis
        std::vector<UrccRequestData> out;
        expect(proxy->urccResStateRequest(req, &out).isOk() && out.size() == 1 &&
               is_stoi_safe(out[0].res_Value),
               "type=0x0f UahGetPowerConsis returns stoi-safe value");
    }
    {
        UrccRequestParcel req;
        req.type = 0x10;  // Uah_fetch_dataset
        std::vector<UrccRequestData> out;
        expect(proxy->urccResStateRequest(req, &out).isOk(), "type=0x10 Uah_fetch_dataset OK");
    }
    {
        UrccRequestParcel req;
        req.type = 0x0b;  // UahGetHistory
        std::vector<UrccRequestData> out;
        expect(proxy->urccResStateRequest(req, &out).isOk(), "type=0x0b UahGetHistory OK");
    }

    // 4. Live A52s SM7325 hardware state queries
    {
        UrccRequestParcel req;
        req.type = 0;
        const int32_t ids[] = {
            0x01020220,  // GPU_BUSY_PERCENTAGE
            0x010200c0,  // GPU_MIN_CLOCK_MHZ_SILVER
            0x010200b0,  // GPU_MAX_CLOCK_MHZ_SILVER
            0x010101a0,  // CPU_FREQ_SCALING_CUR_SILVER
            0x010101b0,  // CPU_FREQ_SCALING_CUR_GOLD
            0x010101c0,  // CPU_FREQ_SCALING_CUR_PRIME
            0x01010c10,  // CPU_CORE_CTL_ACTIVE_CPUS_SILVER
            0x01010c20,  // CPU_CORE_CTL_ACTIVE_CPUS_GOLD
            0x010108a0,  // CPU_FREQ_TARGET_LOAD_SILVER
            0x01010f80,  // CPU_SCHED_UPMIGRATE
            0x01030fc0,  // MEM_DCVS_DDR_BOOST_FREQ
            0x01050040,  // THERMAL_ZONE_TYPE (string -> res_Value == "cpuss-0-usr")
            0x01060000,  // MISC_SCREEN_OFF_STATE (via DRM/backlight)
            0x010115b0,  // CPU_CPUSET_FOREGROUND_CPUS (string -> e.g. "0-6")
        };
        for (int32_t id : ids) {
            UrccRequestData d;
            d.res_Id = id;
            req.mUrccRequestData.push_back(d);
        }
        std::vector<UrccRequestData> out;
        expect(proxy->urccResStateRequest(req, &out).isOk() && out.size() == 14,
               "live SM7325 multi-resource state query returned 14 items");
        bool all_non_null = true;
        for (const auto& item : out) {
            if (!item.res_Value.has_value() || item.res_Value->empty() ||
                !is_stoi_safe(item.res_Path)) {
                all_non_null = false;
            }
            std::cout << "  LIVE res=0x" << std::hex << item.res_Id << std::dec
                      << " val=" << item.res_Value.value_or("<null>")
                      << " desc=" << item.desc.value_or("<null>") << "\n";
        }
        expect(all_non_null, "every returned UrccRequestData has non-null res_Value & stoi-safe res_Path");
        if (out.size() == 14) {
            expect(*out[1].res_Value == "180", "live GPU min MHz == 180");
            expect(*out[2].res_Value == "560", "live GPU max MHz == 560");
            expect(*out[6].res_Value == "4", "live silver active_cpus == 4");
            expect(*out[11].res_Value == "cpuss-0-usr",
                   "live thermal_zone44 type preserved in res_Value == cpuss-0-usr");
            expect(*out[12].res_Value == "0" || *out[12].res_Value == "1",
                   "live screen_off read from DRM/backlight without popen");
            expect(out[13].res_Value->find('-') != std::string::npos ||
                       is_stoi_safe(out[13].res_Value),
                   "live cpuset foreground mask preserved in res_Value");
        }
    }

    // 5. Empty state query returns 4-item telemetry gauge
    {
        UrccRequestParcel req;
        std::vector<UrccRequestData> out;
        expect(proxy->urccResStateRequest(req, &out).isOk() && out.size() == 4,
               "empty state query returns 4 gauge samples");
    }

    // 6. Control request + release handle lifecycle (non-destructive policy0 min boost + restore)
    {
        UrccRequestParcel req;
        req.duration = 2000;
        UrccRequestData d;
        d.res_Id = 0x01010010;  // CPU_FREQ_SCALING_MIN_SILVER
        d.res_Value = std::string("806400");
        req.mUrccRequestData.push_back(d);
        int32_t handle = -1;
        expect(proxy->urccResCtlRequest(req, &handle).isOk() && handle > 0,
               "urccResCtlRequest returns positive handle");
        int32_t rel_rc = -1;
        expect(proxy->urccResCtlRelease(handle, &rel_rc).isOk() && rel_rc == 0,
               "urccResCtlRelease succeeds");
    }

    // 7. Oneway bypass (timed auto-expiry) + uahNotifyExt (pure no-op) + setRelatedSysInfo
    {
        int32_t rc = -1;
        // Set screen ON via urccRuleCtl, then verify uahNotifyExt(1, 0, {}) does NOT flip it OFF!
        expect(proxy->urccRuleCtl(1, 1, {}, &rc).isOk() && rc == 0, "urccRuleCtl(1, 1) screen ON");
        expect(proxy->uahNotifyExt(1, 0, {}, &rc).isOk() && rc == 0, "uahNotifyExt OK");
        UrccRequestParcel sreq;
        UrccRequestData sd;
        sd.res_Id = 0x01060000;  // MISC_SCREEN_OFF_STATE
        sreq.mUrccRequestData.push_back(sd);
        std::vector<UrccRequestData> sout;
        expect(proxy->urccResStateRequest(sreq, &sout).isOk() && sout.size() == 1 &&
               *sout[0].res_Value == "0",
               "uahNotifyExt(1,0) does not corrupt screen-on state");

        // Timed oneway bypass auto-expires without urccResCtlRelease
        UrccRequestParcel req;
        req.duration = 100;
        UrccRequestData d;
        d.res_Id = 0x01030fc0;  // MEM_DCVS_DDR_BOOST_FREQ
        d.res_Value = std::string("2086");
        req.mUrccRequestData.push_back(d);
        expect(proxy->uahResCtlRequestBypass(req).isOk(), "oneway uahResCtlRequestBypass OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        UrccRequestParcel dreq;
        UrccRequestData dd;
        dd.res_Id = 0x01030fc0;
        dreq.mUrccRequestData.push_back(dd);
        std::vector<UrccRequestData> dout;
        expect(proxy->urccResStateRequest(dreq, &dout).isOk() && dout.size() == 1 &&
               *dout[0].res_Value == "762",
               "timed oneway DDR boost auto-expired back to 762");

        expect(proxy->setRelatedSysInfo(0, {1, 2, 3}, &rc).isOk() && rc == 0,
               "setRelatedSysInfo OK");
    }

    // 8. Property get/set (in-memory + safe vendor prefix)
    {
        int32_t rc = -1;
        std::string val;
        expect(proxy->urccPropertySet("test.urcc.key", "hello", &rc).isOk() && rc == 0,
               "urccPropertySet OK");
        expect(proxy->urccPropertyGet("test.urcc.key", &val).isOk() && val == "hello",
               "urccPropertyGet roundtrip == hello");
        val = "sentinel";
        expect(proxy->urccPropertyGet("ro.boot.serialno", &val).isOk() && val.empty(),
               "urccPropertyGet blocks platform neverallow prop (returns empty)");
    }

    // 9. Callback registration (2nd parameter IUrccCallback) + handle isolation + live delivery
    {
        auto cb = ndk::SharedRefBase::make<TestCallback>();
        UrccRequestParcel req;
        int32_t h = -1;
        expect(proxy->urccResListeningRegister(req, cb, &h).isOk() && h > 0,
               "urccResListeningRegister returns positive handle");
        // Calling urccResCtlRelease(h) MUST NOT unregister the listener callback!
        int32_t rel_rc = -1;
        expect(proxy->urccResCtlRelease(h, &rel_rc).isOk() && rel_rc == 0,
               "urccResCtlRelease(listener_handle) OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(650));
        expect(cb->count() >= 1 && cb->last_size() == 4,
               "IUrccCallback still received >=1 live 4-item telemetry callback after urccResCtlRelease");
        int32_t unreg_rc = -1;
        expect(proxy->urccResListeningUnRegister(h, &unreg_rc).isOk() && unreg_rc == 0,
               "urccResListeningUnRegister OK");

        int32_t th = -1;
        expect(proxy->urccThermalListeningRegister({0}, cb, &th).isOk() && th > 0,
               "urccThermalListeningRegister returns positive handle");
        expect(proxy->urccThermalListeningUnRegister(th, &unreg_rc).isOk() && unreg_rc == 0,
               "urccThermalListeningUnRegister OK");
    }

    std::cout << "\nLIVE PROBE SUMMARY: " << gPass << " passed, " << gFail << " failed\n";
    return gFail == 0 ? 0 : 1;
}
