/*
 * OPlus URCC AIDL V1 HAL — service entry point for Samsung Galaxy A52s 5G (SM7325).
 *
 * Registers vendor.oplus.hardware.urcc.IUrcc/default with VINTF stability
 * (hash cae43655eaf0af39cbb6d273c5e2206eebe33a10).
 */
#include "Urcc.h"
#include "debug_log.h"

#include <android/binder_auto_utils.h>
#include <android/binder_ibinder.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/binder_status.h>
#include <android/log.h>
#include <pthread.h>
#include <sched.h>

#include <cstring>
#include <string>

namespace {

constexpr const char* kLogTag = "UrccFramework-halservice";
constexpr const char* kThreadName = "UrccMainThread";

}  // namespace

int main(int /*argc*/, char** /*argv*/) {
    // Allow concurrent binder worker threads for bursty UAH requests.
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    auto service = ndk::SharedRefBase::make<
            aidl::vendor::oplus::hardware::urcc::impl::oplus::Urcc>();

    const std::string instance = std::string(
            aidl::vendor::oplus::hardware::urcc::IUrcc::descriptor) + "/default";

    const binder_status_t status =
            AServiceManager_addService(service->asBinder().get(), instance.c_str());
    if (status != STATUS_OK) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "start urcc hal service failed status:%d",
                            static_cast<int>(status));
        return 1;
    }

    sched_param param{};
    param.sched_priority = 1;
    const int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
    if (rc != 0 && urcc_debug::debug_enabled()) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "SCHED_FIFO not applied (%s); continuing with default scheduler",
                            strerror(rc));
    }
    pthread_setname_np(pthread_self(), kThreadName);

    if (urcc_debug::debug_enabled()) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "Urcc HAL AIDL Service is started.");
    }

    ABinderProcess_joinThreadPool();

    __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Urcc HAL AIDL Service exited.");
    return 1;
}
