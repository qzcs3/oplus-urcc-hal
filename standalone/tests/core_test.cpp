// Comprehensive host unit tests for ColorOS 17 A52s SM7325 UrccCore.
#include "UrccCore.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using aidl::vendor::oplus::hardware::urcc::impl::oplus::LeaseEntry;
using aidl::vendor::oplus::hardware::urcc::impl::oplus::UrccCore;

namespace {

int gPassed = 0;
int gFailed = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::cerr << "FAIL: " << msg << "\n";
    }
}

void write_fixture(const fs::path& root, const std::string& rel, const std::string& content) {
    fs::path p = root / rel.substr(1);
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs << content;
}

std::string read_fixture(const fs::path& root, const std::string& rel) {
    fs::path p = root / rel.substr(1);
    std::ifstream ifs(p, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

void test_id_normalization_and_table() {
    check(UrccCore::resource_count() == 75, "table has 75 resources");
    check(UrccCore::normalize_id(0x01010ba0u) == 0x01010ba0u, "library form unchanged");
    check(UrccCore::normalize_id(0x10010ba0u) == 0x01010ba0u, "framework form normalized");

    UrccCore core;
    check(std::string(core.name_of(0x01010ba0u)) == "CPU_CORE_CTL_MAX_CPUS_GOLD", "lookup lib id");
    check(std::string(core.name_of(0x10010ba0u)) == "CPU_CORE_CTL_MAX_CPUS_GOLD", "lookup fwk id");
    check(std::string(core.name_of(0x0fffffffu)).empty(), "unknown id empty name");
    check(core.path_of(0x01020050u) == "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq", "GPU min path is kgsl");
    check(core.path_of(0x010326a0u) == "/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/available_frequencies", "DDR table path is qcom");
    check(core.path_of(0x01050050u) == "/sys/class/thermal/thermal_zone44/mode", "thermal mode is zone44");
    check(core.path_of(0x01051ff0u) == "/sys/class/thermal/cooling_device0/cur_state", "cooling dev0");
    check(core.path_of(0x0fffffffu) == "0", "unknown path_of returns stoi-safe 0");
}

void test_parsers_and_sanitizers() {
    int64_t v = 0;
    check(UrccCore::parse_strict_i64("12345", &v) && v == 12345, "strict int positive");
    check(UrccCore::parse_strict_i64("  -42 \n", &v) && v == -42, "strict int negative");
    check(!UrccCore::parse_strict_i64("100abc", &v), "reject trailing garbage");
    check(!UrccCore::parse_strict_i64("", &v), "reject empty string");
    check(!UrccCore::parse_strict_i64("   ", &v), "reject whitespace");

    // SM7325 policy0 OPP snapping
    const std::vector<int64_t> p0 = {300000, 691200, 806400, 940800, 1152000, 1324800, 1516800, 1651200, 1804800};
    std::string err;
    int64_t khz = 0;
    check(UrccCore::sanitize_cpufreq_write("0", false, p0, &khz, &err) && khz == 300000, "cpufreq min release=300000");
    check(UrccCore::sanitize_cpufreq_write("-1", true, p0, &khz, &err) && khz == 1804800, "cpufreq max release=1804800");
    check(!UrccCore::sanitize_cpufreq_write("5", false, p0, &khz, &err), "cpufreq reject level 5");
    check(!UrccCore::sanitize_cpufreq_write("100", true, p0, &khz, &err), "cpufreq reject level 100");
    check(UrccCore::sanitize_cpufreq_write("1200", false, p0, &khz, &err) && khz == 1152000, "cpufreq MHz 1200 -> 1152000");
    check(UrccCore::sanitize_cpufreq_write("1500000", false, p0, &khz, &err) && khz == 1516800, "cpufreq 1500000 snaps to 1516800");
    check(UrccCore::sanitize_cpufreq_write("3500000", false, p0, &khz, &err) && khz == 1804800, "cpufreq SD8E 3.5GHz clamps to 1804800");
    check(!UrccCore::sanitize_cpufreq_write("1500abc", false, p0, &khz, &err), "cpufreq rejects trailing garbage");

    // Adreno 642L 4-step clamping
    int64_t hz = 0;
    check(UrccCore::sanitize_gpu_freq_hz("0", false, true, &hz, &err) && hz == 180000000, "gpu min release=180MHz");
    check(UrccCore::sanitize_gpu_freq_hz("-1", true, true, &hz, &err) && hz == 560000000, "gpu max release=560MHz");
    check(UrccCore::sanitize_gpu_freq_hz("300", false, true, &hz, &err) && hz == 320000000, "gpu 300MHz snaps to 320MHz");
    check(UrccCore::sanitize_gpu_freq_hz("450", false, true, &hz, &err) && hz == 450000000, "gpu 450MHz exact");
    check(UrccCore::sanitize_gpu_freq_hz("1100", false, true, &hz, &err) && hz == 560000000, "gpu SD8E 1100MHz clamps to 560MHz");
    check(UrccCore::sanitize_gpu_freq_hz("320000000", false, false, &hz, &err) && hz == 320000000, "gpu Hz exact");
    check(UrccCore::sanitize_gpu_freq_hz("450000", false, false, &hz, &err) && hz == 450000000, "gpu kHz -> Hz");
    check(!UrccCore::sanitize_gpu_freq_hz("2", false, true, &hz, &err), "gpu rejects level 2");
    check(!UrccCore::sanitize_gpu_freq_hz("450MHz", false, true, &hz, &err), "gpu rejects non-numeric suffix");

    // KGSL gpu_busy_percentage parser ("51 %")
    int64_t pct = 0;
    check(UrccCore::parse_gpu_busy_percent("51 %", &pct) && pct == 51, "kgsl busy 51 %");
    check(UrccCore::parse_gpu_busy_percent("  0 % \n", &pct) && pct == 0, "kgsl busy 0 %");
    check(UrccCore::parse_gpu_busy_percent("120%", &pct) && pct == 100, "kgsl busy clamped 100");
    check(!UrccCore::parse_gpu_busy_percent("N/A", &pct), "kgsl busy rejects text");

    // Qualcomm core_ctl global_state parser
    const std::string gs =
        "CPU0\n\tCPU: 0\n\tFirst CPU: 0\n\tBusy%: 10\n\tActive CPUs: 4\n"
        "CPU1\n\tCPU: 1\n\tFirst CPU: 0\n\tBusy%: 30\n\tActive CPUs: 4\n"
        "CPU4\n\tCPU: 4\n\tFirst CPU: 4\n\tBusy%: 60\n\tActive CPUs: 2\n"
        "CPU5\n\tCPU: 5\n\tFirst CPU: 4\n\tBusy%: 40\n\tActive CPUs: 2\n"
        "CPU7\n\tCPU: 7\n\tFirst CPU: 7\n\tBusy%: 80\n\tActive CPUs: 1\n";
    int64_t load = -1, active = -1;
    check(UrccCore::parse_qcom_core_ctl_load(gs, 0, &load) && load == 20, "cluster 0 load=20");
    check(UrccCore::parse_qcom_core_ctl_load(gs, 4, &load) && load == 50, "cluster 4 load=50");
    check(UrccCore::parse_qcom_core_ctl_load(gs, 7, &load) && load == 80, "cluster 7 load=80");
    check(UrccCore::parse_qcom_core_ctl_active(gs, 0, &active) && active == 4, "cluster 0 active=4");
    check(UrccCore::parse_qcom_core_ctl_active(gs, 4, &active) && active == 2, "cluster 4 active=2");
    check(UrccCore::parse_qcom_core_ctl_active(gs, 7, &active) && active == 1, "cluster 7 active=1");

    // Touch boost format ("enable 1" / "enable 0" / "1" / "0")
    int en = -1;
    check(UrccCore::parse_touch_boost_value("enable 1", &en) && en == 1, "touch enable 1");
    check(UrccCore::parse_touch_boost_value("enable 0", &en) && en == 0, "touch enable 0");
    check(UrccCore::parse_touch_boost_value("1", &en) && en == 1, "touch 1");
    check(UrccCore::parse_touch_boost_value("0", &en) && en == 0, "touch 0");
    check(!UrccCore::parse_touch_boost_value("enable foo", &en), "touch rejects garbage");

    // Cpuset mask validation
    check(UrccCore::is_valid_cpuset_mask("0-3"), "cpuset 0-3");
    check(UrccCore::is_valid_cpuset_mask("0-3,4-6,7"), "cpuset 0-3,4-6,7");
    check(!UrccCore::is_valid_cpuset_mask("0-8"), "cpuset rejects cpu 8");
    check(!UrccCore::is_valid_cpuset_mask("5-2"), "cpuset rejects inverted range");
    check(!UrccCore::is_valid_cpuset_mask(""), "cpuset rejects empty");

    // Path safety
    check(!UrccCore::is_safe_path("/sys/devices/../etc/passwd"), "rejects .. traversal");
    check(!UrccCore::is_safe_path("relative/node"), "rejects relative path");
    check(!UrccCore::is_safe_path("/sys/devices/\\bad"), "rejects backslash");
    check(UrccCore::is_safe_path("/sys/class/kgsl/kgsl-3d0/devfreq/min_freq"), "accepts clean kgsl path");
}

void test_fixture_reads_writes_and_leases() {
    fs::path tmp = fs::temp_directory_path() / ("urcc_core_test_" + std::to_string(getpid()));
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    // Populate realistic A52s SM7325 mock sysfs tree
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy0/scaling_available_frequencies",
                  "300000 691200 806400 940800 1152000 1324800 1516800 1651200 1804800\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy0/scaling_min_freq", "300000\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq", "1804800\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy4/scaling_available_frequencies",
                  "691200 940800 1228800 1344000 1516800 1651200 1900800 2054400 2131200 2400000\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy4/scaling_min_freq", "691200\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy4/scaling_max_freq", "2400000\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy7/scaling_available_frequencies",
                  "806400 1056000 1324800 1516800 1766400 1862400 2035200 2208000 2380800 2400000\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy7/scaling_min_freq", "806400\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy7/scaling_max_freq", "2400000\n");

    write_fixture(tmp, "/sys/devices/system/cpu/cpu0/core_ctl/active_cpus", "4\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu0/core_ctl/min_cpus", "1\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu0/core_ctl/max_cpus", "4\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu0/core_ctl/busy_up_thres", "0 0 0 0\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu4/core_ctl/active_cpus", "2\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu4/core_ctl/min_cpus", "2\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu4/core_ctl/max_cpus", "3\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu4/core_ctl/busy_up_thres", "60 60 60\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu7/core_ctl/active_cpus", "0\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu7/core_ctl/min_cpus", "0\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu7/core_ctl/max_cpus", "1\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu0/core_ctl/global_state",
                  "CPU0\n\tFirst CPU: 0\n\tBusy%: 15\n\tActive CPUs: 4\n"
                  "CPU4\n\tFirst CPU: 4\n\tBusy%: 35\n\tActive CPUs: 2\n"
                  "CPU7\n\tFirst CPU: 7\n\tBusy%: 5\n\tActive CPUs: 0\n");

    write_fixture(tmp, "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", "42 %\n");
    write_fixture(tmp, "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq", "180000000\n");
    write_fixture(tmp, "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq", "560000000\n");
    write_fixture(tmp, "/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq", "320000000\n");
    write_fixture(tmp, "/sys/class/kgsl/kgsl-3d0/min_pwrlevel", "3\n");

    write_fixture(tmp, "/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/available_frequencies",
                  "762 1720 2086 2597 2929 3879 5161 5931 6515 7980 8136\n");
    write_fixture(tmp, "/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/min_freq", "762\n");

    write_fixture(tmp, "/proc/sys/kernel/sched_upmigrate", "94\t94\n");
    write_fixture(tmp, "/proc/sys/kernel/sched_downmigrate", "65\t85\n");
    write_fixture(tmp, "/proc/sys/kernel/sched_group_upmigrate", "100\n");
    write_fixture(tmp, "/proc/sys/kernel/sched_group_downmigrate", "85\n");
    write_fixture(tmp, "/proc/sys/kernel/sched_min_task_util_for_colocation", "35\n");
    write_fixture(tmp, "/proc/sys/kernel/sched_ravg_window_nr_ticks", "4\n");
    write_fixture(tmp, "/sys/devices/system/cpu/cpu_boost/sched_boost_on_input", "0\n");

    write_fixture(tmp, "/dev/cpuset/foreground/cpus", "0-6\n");
    write_fixture(tmp, "/sys/class/thermal/thermal_zone44/temp", "31200\n");
    write_fixture(tmp, "/sys/class/thermal/thermal_zone44/mode", "enabled\n");
    write_fixture(tmp, "/sys/class/thermal/thermal_zone44/type", "cpuss-0-usr\n");
    write_fixture(tmp, "/sys/class/thermal/cooling_device0/cur_state", "0\n");
    write_fixture(tmp, "/sys/class/drm/card0-DSI-1/dpms", "Off\n");
    write_fixture(tmp, "/sys/class/backlight/panel0-backlight/actual_brightness", "0\n");

    UrccCore core(tmp.string());
    std::string err;

    // Reads
    check(core.read(0x01020220u) == "42", "read GPU_BUSY_PERCENTAGE == 42");
    check(core.read(0x010200c0u) == "180", "read GPU_MIN_CLOCK_MHZ == 180");
    check(core.read(0x010200b0u) == "560", "read GPU_MAX_CLOCK_MHZ == 560");
    check(core.read(0x01010c10u) == "4", "read active silver == 4");
    check(core.read(0x01010c20u) == "2", "read active gold == 2");
    check(core.read(0x01010c30u) == "0", "read active prime == 0");
    check(core.read(0x010108a0u) == "15", "read load silver == 15");
    check(core.read(0x010108b0u) == "35", "read load gold == 35");
    check(core.read(0x010108c0u) == "5", "read load prime == 5");
    check(core.read(0x01010f80u) == "94", "read sched_upmigrate == 94");
    check(core.read(0x01010f90u) == "65", "read sched_downmigrate == 65");
    check(core.read(0x01011040u) == "35", "read colocation == 35");
    check(core.read(0x01011070u) == "4", "read window_ticks == 4");
    check(core.read(0x01050030u) == "-1", "thermal cdev weight absent -> -1");
    check(core.read(0x01050050u) == "enabled", "thermal zone44 mode");
    check(core.read(0x01050040u) == "cpuss-0-usr", "thermal zone44 type");
    check(core.read(0x01060000u) == "1", "screen_off fallback via DRM dpms Off == 1");

    int64_t mc = 0;
    check(core.read_cpu_temp_millic(&mc) && mc == 31200, "thermal_zone44 temp == 31200");

    // Rule-controlled screen state overrides sysfs
    core.set_screen_off(false);
    check(core.read(0x01060000u) == "0", "screen_off via ruleCtl ON == 0");
    core.set_screen_off(true);
    check(core.read(0x01060000u) == "1", "screen_off via ruleCtl OFF == 1");

    // Writes with SM7325 OPP snapping & lease restoration
    LeaseEntry l1, l2;
    check(core.apply(0x01010020u, "1950000", &err, &l1), "apply policy4 min 1950000");
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy4/scaling_min_freq") == "1900800",
          "policy4 1950000 snapped to 1900800");
    core.record_lease(10, {l1}, 0);

    check(core.apply(0x01010020u, "1300000", &err, &l2), "apply policy4 min 1300000");
    core.record_lease(11, {l2}, 0);
    // Recompute keeps the max of active leases (1900800 > 1344000)!
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy4/scaling_min_freq") == "1900800",
          "stacked leases hold max floor 1900800");
    core.release_lease(10);
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy4/scaling_min_freq") == "1344000",
          "releasing higher lease drops floor to remaining lease 1344000");
    core.release_lease(11);
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy4/scaling_min_freq") == "691200",
          "releasing final lease restores SM7325 policy4 baseline 691200");

    // GPU MHz write snapped to Adreno 642L 450000000 Hz + release restores 180000000
    LeaseEntry lgpu;
    check(core.apply(0x010200c0u, "440", &err, &lgpu), "apply GPU min 440MHz");
    check(read_fixture(tmp, "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq") == "450000000",
          "GPU 440MHz snapped to 450000000 Hz");
    core.record_lease(20, {lgpu}, 0);
    core.release_lease(20);
    check(read_fixture(tmp, "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq") == "180000000",
          "GPU release restores 180000000 Hz");

    // Timed lease expiration
    LeaseEntry ltimed;
    check(core.apply(0x01030fc0u, "5000", &err, &ltimed), "apply DDR boost 5000");
    check(read_fixture(tmp, "/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/min_freq") == "5161",
          "DDR 5000 snapped to 5161");
    core.record_lease(30, {ltimed}, 25);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    core.purge_expired_leases();
    check(read_fixture(tmp, "/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/min_freq") == "762",
          "expired DDR lease restores 762");

    // WALT scheduler writes
    check(core.apply(0x010112f0u, "enable 1", &err), "touch boost enable 1");
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpu_boost/sched_boost_on_input") == "1", "sched_boost_on_input == 1");
    check(core.apply(0x010112f0u, "enable 0", &err), "touch boost enable 0");
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpu_boost/sched_boost_on_input") == "0", "sched_boost_on_input == 0");
    check(core.apply(0x01010f80u, "80", &err), "sched_upmigrate single int");
    check(read_fixture(tmp, "/proc/sys/kernel/sched_upmigrate") == "80 80", "sched_upmigrate wrote 80 80");
    check(core.apply(0x01011040u, "-1", &err), "colocation release sentinel");
    check(read_fixture(tmp, "/proc/sys/kernel/sched_min_task_util_for_colocation") == "35", "colocation restored 35");
    check(core.apply(0x01011070u, "3", &err), "window_ticks 3");
    check(read_fixture(tmp, "/proc/sys/kernel/sched_ravg_window_nr_ticks") == "3", "window_ticks == 3");

    // core_ctl clamping (silver min_cpus never drops to 0)
    check(core.apply(0x01010b10u, "0", &err), "core_ctl silver min 0 clamps to 1");
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpu0/core_ctl/min_cpus") == "1", "silver min_cpus == 1");
    check(core.apply(0x01010ba0u, "8", &err), "core_ctl gold max 8 clamps to 3");
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpu4/core_ctl/max_cpus") == "3", "gold max_cpus == 3");

    // Thermal ceiling no-op safety (never modifies scaling_max_freq)
    check(core.apply(0x010100a0u, "300000", &err), "scaling_max_freq no-op accepted");
    check(read_fixture(tmp, "/sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq") == "1804800",
          "scaling_max_freq untouched by URCC");

    // Disallowed / traversal path rejected
    check(!core.write_node("/sys/devices/system/cpu/cpufreq/../../../etc/hosts", "1", &err),
          "traversal write rejected");
    check(!core.write_node("/sys/class/devfreq/13000000.mali/min_freq", "100", &err),
          "MTK mali path rejected");
    check(!core.write_node("/dev/cpuset/foreground/cpus", "0-9", &err),
          "invalid cpuset rejected");
    check(core.write_node("/dev/cpuset/foreground/cpus", "0-5", &err),
          "valid cpuset accepted");
    check(read_fixture(tmp, "/dev/cpuset/foreground/cpus") == "0-5", "cpuset written");

    fs::remove_all(tmp);
}

}  // namespace

int main() {
    test_id_normalization_and_table();
    test_parsers_and_sanitizers();
    test_fixture_reads_writes_and_leases();
    std::cout << "UrccCore host unit tests: " << gPassed << " passed, " << gFailed << " failed\n";
    return gFailed == 0 ? 0 : 1;
}
