# OPlus URCC HAL (ColorOS 17 V1 — Samsung Galaxy A52s 5G / SM7325)

Native implementation of `vendor.oplus.hardware.urcc.IUrcc/default` (V1, hash `cae43655eaf0af39cbb6d273c5e2206eebe33a10`) adapted for ColorOS 17.0.1 (Android 17) on Samsung Galaxy A52s 5G (`a52sxq`, Snapdragon 778G / SM7325, Adreno 642L, `5.4.302-NovaKernel`).

## Key Capabilities & ColorOS 17 Compatibility

- **Exact ColorOS 17 V1 Wire Parity (`16/16` `BpUrcc`, `3/3` `BpUrccCallback`):**
  - `@VintfStability` (`AIBinder_markVintfStability`) on both `IUrcc` and `IUrccCallback`
  - `oneway` transactions (`FLAG_ONEWAY | FLAG_PRIVATE_LOCAL = 0x10000001`) on `IUrcc::uahResCtlRequestBypass` (txn 14) and `IUrccCallback::onCallback` (txn 1)
  - `@nullable String` fields in `UrccRequestData`, guaranteed non-null and `std::stoi`-safe on every reply so `liboplus-uah-client.so` never aborts on `std::optional::value()`
  - ColorOS 17 `urccResStateRequest` special `request.type` dispatch: `0x0b` (`UahGetHistory`), `0x0d` (`UahGetPMStatus`), `0x0f` (`UahGetPowerConsis`), `0x10` (`Uah_fetch_dataset`), `0x11` (`UahGetFeatureStatus`)
  - Dual-argument `urccResListeningRegister(UrccRequestParcel, IUrccCallback)` matching `liboplus-uah-client.so`
- **Verified Live A52s SM7325 Hardware Bindings (Zero MTK/Transsion paths):**
  - **CPU OPPs:** `policy0` (`300000..1804800`, 9 OPPs), `policy4` (`691200..2400000`, 10 OPPs), `policy7` (`806400..2400000`, 10 OPPs); all `scaling_min_freq` writes strictly snapped to valid OPPs, `scaling_max_freq` no-op so Thermal HAL owns ceilings
  - **Qualcomm `core_ctl`:** Direct `/sys/devices/system/cpu/cpu{0,4,7}/core_ctl/active_cpus` + `First CPU:`-scoped `global_state` `Busy%:` parsing
  - **GPU (Adreno 642L):** `/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage` (`"51 %"` stripped for `stoi`-safety) and `/sys/class/kgsl/kgsl-3d0/devfreq/{min_freq,max_freq,cur_freq}` strictly snapped to `{180, 320, 450, 560}` MHz
  - **Memory / Devfreq:** `soc:qcom,cpu-llcc-ddr-bw` (`762..8136`), `soc:qcom,cpu-cpu-llcc-bw`, `kgsl-busmon`, `1d84000.ufshc`
  - **WALT Scheduler & Touch Boost:** `/proc/sys/kernel/sched_{upmigrate,downmigrate,group_upmigrate,group_downmigrate,min_task_util_for_colocation,ravg_window_nr_ticks}` + `/sys/devices/system/cpu/cpu_boost/sched_boost_on_input` (parses ColorOS 17 `"enable 1"` / `"enable 0"`)
  - **Thermal:** `/sys/class/thermal/thermal_zone44` (`cpuss-0-usr`) + `cooling_device{0,1,2}` (`thermal-cpufreq-{0,4,7}`)
  - **Screen State (Zero `popen`/`dumpsys`):** Tracked from `urccRuleCtl(type=1)` with kernel fallback `/sys/class/drm/card0-DSI-1/dpms` and `/sys/class/backlight/panel0-backlight/actual_brightness`
  - **Reversible Floor Leases:** Monotonic positive handles (`1..128` cap), timed expiration, and baseline restoration on `urccResCtlRelease`
  - **Treble / SELinux Safety:** `urccPropertyGet`/`urccPropertySet` strictly scoped to vendor/URCC prefixes (`vendor.urcc.`, `persist.vendor.urcc.`, `persist.vendor.oplus.urcc.`, `ro.vendor.urcc.`, `ro.hardware`, `ro.board.platform`)

## Layout

- `aidl/` — `@VintfStability` V1 AIDL interface and parcelables under `vendor/oplus/hardware/urcc/`
- `src/` — Standalone C++20 HAL service (`main.cpp`, `Urcc.{h,cpp}`, `UrccCore.{h,cpp}`, `UrccResourceTable.inc`, `debug_log.h`, `compat_include/`)
- `standalone/` — NDK 27 + SDK 34 `aidl` standalone build (`build.sh`), binary/ABI/string verifier (`verify.sh`), host unit tests (`tests/core_test.cpp`), and live on-device Binder probe (`tools/v1_local_probe.cpp`)
- `rust/` — Lockstep Rust implementation (`lib.rs`, `core.rs`, `table.rs`, `wire.rs`, `io_shim.rs`, `hal.rs`, `bin/urcc_service.rs`, `bin/urcc_probe.rs`)
- `scripts/` — Init `.rc` and VINTF XML manifest templates

## Standalone Build & Verification (NDK 27 + SDK `aidl` 34)

```sh
./standalone/build.sh
./standalone/verify.sh
```

`standalone/build.sh` generates V1 AIDL NDK stubs, compiles the AArch64 PIE binary strictly against LL-NDK (`libbinder_ndk.so`, `liblog.so`, `libdl.so`, `libc.so` with static `libc++`), emits ready-to-stage artifacts under `standalone/dist/vendor/`, builds `standalone/build/v1_local_probe`, and runs the 110-check host unit test suite (`standalone/build/core_test_host`).

Rust unit tests:

```sh
cd rust && cargo test --all-targets --offline
```

## Debug Logging

Verbose logging is off by default. Enable via vendor property (never `persist.sys.*`):

```sh
adb shell setprop persist.vendor.oplus.urcc.debug 1
```
