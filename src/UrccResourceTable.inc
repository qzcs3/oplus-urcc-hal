// Resource table for the ColorOS 17 OPlus URCC HAL on Samsung Galaxy A52s 5G
// (SM7325 / Snapdragon 778G 5G / Adreno 642L / 5.4.302-NovaKernel).
//
// Kept in lockstep with rust/src/table.rs and scripts/gen_urcc_resource_table.py.
// Every sysfs/procfs path below has been verified live on a52sxq.

const UrccResource kUrccResources[] = {
    // --- CPU: core_ctl (Qualcomm SM7325 cpu0/cpu4/cpu7) --------------------
    {0x01010c20, "CPU_CORE_CTL_ACTIVE_CPUS_GOLD", 1, Kind::kDerived, nullptr, "cluster_active_1"},
    {0x01010c30, "CPU_CORE_CTL_ACTIVE_CPUS_PRIME", 1, Kind::kDerived, nullptr, "cluster_active_2"},
    {0x01010c10, "CPU_CORE_CTL_ACTIVE_CPUS_SILVER", 1, Kind::kDerived, nullptr, "cluster_active_0"},
    {0x01010c40, "CPU_CORE_CTL_ACTIVE_CPUS_TITANIUM", 1, Kind::kDerived, nullptr, "cluster_active_3"},
    {0x01010ba0, "CPU_CORE_CTL_MAX_CPUS_GOLD", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpu4/core_ctl/max_cpus", nullptr},
    {0x01011df0, "CPU_CORE_CTL_MAX_CPUS_GOLD_THERMAL_BOOST", 1, Kind::kDerived, nullptr, "core_ctl_busy_up_1"},
    {0x01010bb0, "CPU_CORE_CTL_MAX_CPUS_PRIME", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpu7/core_ctl/max_cpus", nullptr},
    {0x01011e00, "CPU_CORE_CTL_MAX_CPUS_PRIME_THERMAL_BOOST", 1, Kind::kDerived, nullptr, "core_ctl_busy_up_2"},
    {0x01010b90, "CPU_CORE_CTL_MAX_CPUS_SILVER", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpu0/core_ctl/max_cpus", nullptr},
    {0x01011de0, "CPU_CORE_CTL_MAX_CPUS_SILVER_THERMAL_BOOST", 1, Kind::kDerived, nullptr, "core_ctl_busy_up_0"},
    {0x01010bc0, "CPU_CORE_CTL_MAX_CPUS_TITANIUM", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpu7/core_ctl/max_cpus", nullptr},
    {0x01011e10, "CPU_CORE_CTL_MAX_CPUS_TITANIUM_THERMAL_BOOST", 1, Kind::kDerived, nullptr, "core_ctl_busy_up_2"},
    {0x01010b20, "CPU_CORE_CTL_MIN_CPUS_GOLD", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpu4/core_ctl/min_cpus", nullptr},
    {0x01010b30, "CPU_CORE_CTL_MIN_CPUS_PRIME", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpu7/core_ctl/min_cpus", nullptr},
    {0x01010b10, "CPU_CORE_CTL_MIN_CPUS_SILVER", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpu0/core_ctl/min_cpus", nullptr},
    {0x01010b40, "CPU_CORE_CTL_MIN_CPUS_TITANIUM", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpu7/core_ctl/min_cpus", nullptr},
    // --- CPU: cpusets ------------------------------------------------------
    {0x01011590, "CPU_CPUSET_BACKGROUND_CPUS", 1, Kind::kReadWrite, "/dev/cpuset/background/cpus", nullptr},
    {0x01011690, "CPU_CPUSET_CAMERA_BACKGROUND_CPUS", 1, Kind::kReadWrite, "/dev/cpuset/camera-background/cpus", nullptr},
    {0x010115e0, "CPU_CPUSET_DISPLAY_CPUS", 1, Kind::kReadWrite, "/dev/cpuset/display/cpus", nullptr},
    {0x010115b0, "CPU_CPUSET_FOREGROUND_CPUS", 1, Kind::kReadWrite, "/dev/cpuset/foreground/cpus", nullptr},
    {0x010115d0, "CPU_CPUSET_SURFACEFLINGER_CPUS", 1, Kind::kReadWrite, "/dev/cpuset/sf/cpus", nullptr},
    {0x010115c0, "CPU_CPUSET_SYSTEM_BACKGROUND_CPUS", 1, Kind::kReadWrite, "/dev/cpuset/system-background/cpus", nullptr},
    {0x010115a0, "CPU_CPUSET_TOP_APP_CPUS", 1, Kind::kReadWrite, "/dev/cpuset/top-app/cpus", nullptr},
    // --- CPU: MTK/OPlus-absent virtual toggles (clean in-memory state) -----
    {0x01011900, "CPU_FPSGO_FBT_SWITCH_IDLEPREFER", 1, Kind::kDerived, nullptr, "virtual_zero"},
    {0x01011910, "CPU_FPSGO_FORCE_ONOFF", 1, Kind::kApplied, nullptr, "fpsgo_onoff"},
    {0x010103a0, "CPU_FREQ_BOUNCING_ENABLE", 1, Kind::kApplied, nullptr, "bouncing_enable"},
    // --- CPU: cpufreq (policy0 300-1804.8MHz, policy4 691.2-2400MHz, policy7 806.4-2400MHz)
    {0x01010130, "CPU_FREQ_SCALING_AVAILABLE_GOLD", 1, Kind::kRead, "/sys/devices/system/cpu/cpufreq/policy4/scaling_available_frequencies", nullptr},
    {0x01010140, "CPU_FREQ_SCALING_AVAILABLE_PRIME", 1, Kind::kRead, "/sys/devices/system/cpu/cpufreq/policy7/scaling_available_frequencies", nullptr},
    {0x01010120, "CPU_FREQ_SCALING_AVAILABLE_SILVER", 1, Kind::kRead, "/sys/devices/system/cpu/cpufreq/policy0/scaling_available_frequencies", nullptr},
    {0x01010150, "CPU_FREQ_SCALING_AVAILABLE_TITANIUM", 1, Kind::kRead, "/sys/devices/system/cpu/cpufreq/policy7/scaling_available_frequencies", nullptr},
    {0x010101b0, "CPU_FREQ_SCALING_CUR_GOLD", 1, Kind::kRead, "/sys/devices/system/cpu/cpufreq/policy4/scaling_cur_freq", nullptr},
    {0x010101c0, "CPU_FREQ_SCALING_CUR_PRIME", 1, Kind::kRead, "/sys/devices/system/cpu/cpufreq/policy7/scaling_cur_freq", nullptr},
    {0x010101a0, "CPU_FREQ_SCALING_CUR_SILVER", 1, Kind::kRead, "/sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq", nullptr},
    {0x010101d0, "CPU_FREQ_SCALING_CUR_TITANIUM", 1, Kind::kRead, "/sys/devices/system/cpu/cpufreq/policy7/scaling_cur_freq", nullptr},
    {0x010100b0, "CPU_FREQ_SCALING_MAX_GOLD", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy4/scaling_max_freq", nullptr},
    {0x01011e70, "CPU_FREQ_SCALING_MAX_GOLD_THERMAL_BOOST", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy4/scaling_max_freq", nullptr},
    {0x010100c0, "CPU_FREQ_SCALING_MAX_PRIME", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy7/scaling_max_freq", nullptr},
    {0x01011e80, "CPU_FREQ_SCALING_MAX_PRIME_THERMAL_BOOST", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy7/scaling_max_freq", nullptr},
    {0x010100a0, "CPU_FREQ_SCALING_MAX_SILVER", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq", nullptr},
    {0x01011e60, "CPU_FREQ_SCALING_MAX_SILVER_THERMAL_BOOST", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq", nullptr},
    {0x010100d0, "CPU_FREQ_SCALING_MAX_TITANIUM", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy7/scaling_max_freq", nullptr},
    {0x01011e90, "CPU_FREQ_SCALING_MAX_TITANIUM_THERMAL_BOOST", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy7/scaling_max_freq", nullptr},
    {0x01010020, "CPU_FREQ_SCALING_MIN_GOLD", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy4/scaling_min_freq", nullptr},
    {0x01010030, "CPU_FREQ_SCALING_MIN_PRIME", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy7/scaling_min_freq", nullptr},
    {0x01010010, "CPU_FREQ_SCALING_MIN_SILVER", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy0/scaling_min_freq", nullptr},
    {0x01010040, "CPU_FREQ_SCALING_MIN_TITANIUM", 1, Kind::kReadWrite, "/sys/devices/system/cpu/cpufreq/policy7/scaling_min_freq", nullptr},
    // --- CPU: cluster load & Qualcomm WALT scheduler -----------------------
    {0x010108b0, "CPU_FREQ_TARGET_LOAD_GOLD", 1, Kind::kDerived, nullptr, "cluster_load_1"},
    {0x010108c0, "CPU_FREQ_TARGET_LOAD_PRIME", 1, Kind::kDerived, nullptr, "cluster_load_2"},
    {0x010108a0, "CPU_FREQ_TARGET_LOAD_SILVER", 1, Kind::kDerived, nullptr, "cluster_load_0"},
    {0x01010f90, "CPU_SCHED_DOWNMIGRATE", 1, Kind::kApplied, nullptr, "sched_downmigrate"},
    {0x01010fc0, "CPU_SCHED_GROUP_DOWNMIGRATE", 1, Kind::kReadWrite, "/proc/sys/kernel/sched_group_downmigrate", nullptr},
    {0x01010fb0, "CPU_SCHED_GROUP_UPMIGRATE", 1, Kind::kReadWrite, "/proc/sys/kernel/sched_group_upmigrate", nullptr},
    {0x01011040, "CPU_SCHED_MIN_TASK_UTIL_FOR_COLOCATION", 1, Kind::kApplied, nullptr, "colocation"},
    {0x010112f0, "CPU_SCHED_TOUCH_BOOST", 1, Kind::kApplied, nullptr, "touch_boost"},
    {0x01010f80, "CPU_SCHED_UPMIGRATE", 1, Kind::kApplied, nullptr, "sched_upmigrate"},
    {0x01011070, "CPU_SCHED_WINDOW_TICKS_UPDATE", 1, Kind::kApplied, nullptr, "window_ticks"},
    // --- GPU: Adreno 642L (/sys/class/kgsl/kgsl-3d0, 180/320/450/560 MHz) --
    {0x01020220, "GPU_BUSY_PERCENTAGE", 2, Kind::kDerived, nullptr, "gpu_busy"},
    {0x01020090, "GPU_FREQ_SCALING_CUR_SILVER", 2, Kind::kRead, "/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq", nullptr},
    {0x01020060, "GPU_FREQ_SCALING_MAX_SILVER", 2, Kind::kReadWrite, "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq", nullptr},
    {0x01020050, "GPU_FREQ_SCALING_MIN_SILVER", 2, Kind::kReadWrite, "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq", nullptr},
    {0x01021ff0, "GPU_HARD_FREQ_SCALING_MAX_SILVER", 2, Kind::kReadWrite, "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq", nullptr},
    {0x01021fe0, "GPU_HARD_FREQ_SCALING_MIN_SILVER", 2, Kind::kReadWrite, "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq", nullptr},
    {0x010200b0, "GPU_MAX_CLOCK_MHZ_SILVER", 2, Kind::kApplied, nullptr, "gpu_max_mhz"},
    {0x01020080, "GPU_MAX_CORE_SILVER", 2, Kind::kRead, "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq", nullptr},
    {0x010200c0, "GPU_MIN_CLOCK_MHZ_SILVER", 2, Kind::kApplied, nullptr, "gpu_min_mhz"},
    {0x01020070, "GPU_MIN_CORE_SILVER", 2, Kind::kRead, "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq", nullptr},
    // --- Memory: Qualcomm SM7325 DDR BW devfreq ----------------------------
    {0x01030fc0, "MEM_DCVS_DDR_BOOST_FREQ", 3, Kind::kReadWrite, "/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/min_freq", nullptr},
    {0x010326a0, "MEM_DCVS_DRAM_OPP_TABLE", 3, Kind::kRead, "/sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/available_frequencies", nullptr},
    // --- Misc: Screen state (urccRuleCtl + DRM/backlight fallback, zero popen)
    {0x01060000, "MISC_SCREEN_OFF_STATE", 6, Kind::kDerived, nullptr, "screen_off"},
    // --- Thermal: SM7325 cpuss-0-usr (thermal_zone44) & thermal-cpufreq-0/4/7
    {0x01051fe0, "THERMAL_BOOST_ALL_BREAK_LIMIT", 5, Kind::kRead, "/sys/class/thermal/cooling_device2/cur_state", nullptr},
    {0x01051ff0, "THERMAL_BOOST_BREAK_LEVEL", 5, Kind::kRead, "/sys/class/thermal/cooling_device0/cur_state", nullptr},
    {0x01051fd0, "THERMAL_BOOST_SERIOUS_LEVEL", 5, Kind::kRead, "/sys/class/thermal/cooling_device1/cur_state", nullptr},
    {0x01050030, "THERMAL_ZONE_CDEV_WEIGHT", 5, Kind::kDerived, nullptr, "thermal_cdev_weight"},
    {0x01050050, "THERMAL_ZONE_MODE", 5, Kind::kRead, "/sys/class/thermal/thermal_zone44/mode", nullptr},
    {0x01050040, "THERMAL_ZONE_TYPE", 5, Kind::kRead, "/sys/class/thermal/thermal_zone44/type", nullptr},
};

const size_t kUrccResourceCount = sizeof(kUrccResources) / sizeof(kUrccResources[0]);
