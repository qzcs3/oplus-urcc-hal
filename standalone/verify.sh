#!/usr/bin/env bash
# Offline verification of the ColorOS 17 V1 A52s SM7325 OPlus URCC HAL.
set -uo pipefail

HERE_VERIFY="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_VERIFY="$(cd "$HERE_VERIFY/.." && pwd)"
WORK="$HERE_VERIFY/build/verify_work"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

BIN="${1:-$HERE_VERIFY/dist/vendor/bin/hw/vendor.oplus.hardware.urcc-service}"
[ -f "$BIN" ] || { echo "FAIL: $BIN does not exist"; exit 1; }

fail=0
check() {
    local name="$1"; shift
    if "$@" >/dev/null 2>&1; then
        echo "PASS  $name"
    else
        echo "FAIL  $name"
        fail=1
    fi
}

echo "== artifact =="
file "$BIN"

check "ELF64 AArch64 PIE" bash -c "file '$BIN' | grep -q 'ELF 64-bit LSB pie executable, ARM aarch64'"
check "Android linker64" bash -c "file '$BIN' | grep -q '/system/bin/linker64'"

echo
echo "== dynamic dependencies (strict LL-NDK) =="
NEEDED="$(llvm-readelf -d "$BIN" 2>/dev/null | grep NEEDED | sed 's/.*\[\(.*\)\]/\1/')"
echo "$NEEDED" | sed 's/^/  /'
for lib in $NEEDED; do
    case "$lib" in
        libc.so|libdl.so|libm.so|liblog.so|libbinder_ndk.so)
            echo "PASS  $lib is LL-NDK / bionic core" ;;
        *)
            echo "FAIL  $lib is NOT allowed in vendor LL-NDK binary"
            fail=1 ;;
    esac
done

echo
echo "== VINTF stability import =="
llvm-nm -D --undefined-only "$BIN" > "$WORK/undef.txt" 2>/dev/null
if grep -q 'AIBinder_markVintfStability' "$WORK/undef.txt"; then
    echo "PASS  AIBinder_markVintfStability imported"
else
    echo "FAIL  AIBinder_markVintfStability NOT imported (VINTF stability broken!)"
    fail=1
fi

echo
echo "== interface identity (ColorOS 17 V1) =="
llvm-strings -n 6 "$BIN" > "$WORK/strings.txt"
for needle in \
    vendor.oplus.hardware.urcc.IUrcc \
    vendor.oplus.hardware.urcc.IUrccCallback \
    cae43655eaf0af39cbb6d273c5e2206eebe33a10; do
    if grep -qxF "$needle" "$WORK/strings.txt"; then
        echo "PASS  present: $needle"
    else
        echo "FAIL  missing: $needle"
        fail=1
    fi
done

echo
echo "== ABI parity vs donor V1-ndk.so (if present) =="
DONOR_NDK="$ROOT_VERIFY/../../Decompilation/oplus-urcc/oplus-urcc_V1/bin/vendor.oplus.hardware.urcc-V1-ndk.so"
GEN_IURCC_OBJ="$(find "$HERE_VERIFY/build/obj" -name '*IUrcc.cpp.o' 2>/dev/null | head -n 1 || true)"
GEN_CB_OBJ="$(find "$HERE_VERIFY/build/obj" -name '*IUrccCallback.cpp.o' 2>/dev/null | head -n 1 || true)"
if [ -f "$DONOR_NDK" ] && [ -n "$GEN_IURCC_OBJ" ] && [ -f "$GEN_IURCC_OBJ" ]; then
    llvm-nm -D --defined-only "$DONOR_NDK" | awk '$2 == "T" && $3 ~ /^_ZN4aidl.*6BpUrcc[0-9]/ {print $3}' | sort -u > "$WORK/donor_bp.txt"
    llvm-nm --defined-only "$GEN_IURCC_OBJ" | awk '$2 == "T" && $3 ~ /^_ZN4aidl.*6BpUrcc[0-9]/ {print $3}' | sed 's/St6__ndk1/St3__1/g' | sort -u > "$WORK/gen_bp.txt"
    DONOR_CNT="$(wc -l < "$WORK/donor_bp.txt")"
    if diff -u "$WORK/donor_bp.txt" "$WORK/gen_bp.txt" > "$WORK/bp_diff.txt"; then
        echo "PASS  BpUrcc method signatures 100% identical to donor V1-ndk.so ($DONOR_CNT/$DONOR_CNT)"
    else
        echo "FAIL  BpUrcc symbol mismatch vs donor V1-ndk.so:"
        cat "$WORK/bp_diff.txt"
        fail=1
    fi
    if [ -n "$GEN_CB_OBJ" ] && [ -f "$GEN_CB_OBJ" ]; then
        llvm-nm -D --defined-only "$DONOR_NDK" | awk '$2 == "T" && $3 ~ /^_ZN4aidl.*14BpUrccCallback[0-9]/ {print $3}' | sort -u > "$WORK/donor_cb.txt"
        llvm-nm --defined-only "$GEN_CB_OBJ" | awk '$2 == "T" && $3 ~ /^_ZN4aidl.*14BpUrccCallback[0-9]/ {print $3}' | sed 's/St6__ndk1/St3__1/g' | sort -u > "$WORK/gen_cb.txt"
        CB_CNT="$(wc -l < "$WORK/donor_cb.txt")"
        if diff -u "$WORK/donor_cb.txt" "$WORK/gen_cb.txt" > "$WORK/cb_diff.txt"; then
            echo "PASS  BpUrccCallback method signatures 100% identical to donor V1-ndk.so ($CB_CNT/$CB_CNT)"
        else
            echo "FAIL  BpUrccCallback symbol mismatch vs donor V1-ndk.so:"
            cat "$WORK/cb_diff.txt"
            fail=1
        fi
    fi
else
    echo "SKIP  donor V1-ndk.so or generated objects not found"
fi

echo
echo "== verified A52s SM7325 paths =="
for needle in \
    /sys/class/kgsl/kgsl-3d0/gpu_busy_percentage \
    /sys/class/kgsl/kgsl-3d0/devfreq/min_freq \
    /sys/class/kgsl/kgsl-3d0/devfreq/max_freq \
    /sys/class/kgsl/kgsl-3d0/devfreq/cur_freq \
    /sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/min_freq \
    /sys/class/devfreq/soc:qcom,cpu-llcc-ddr-bw/available_frequencies \
    /sys/devices/system/cpu/cpufreq/policy0/scaling_min_freq \
    /sys/devices/system/cpu/cpufreq/policy4/scaling_min_freq \
    /sys/devices/system/cpu/cpufreq/policy7/scaling_min_freq \
    /sys/devices/system/cpu/cpu_boost/sched_boost_on_input \
    /proc/sys/kernel/sched_upmigrate \
    /proc/sys/kernel/sched_downmigrate \
    /proc/sys/kernel/sched_ravg_window_nr_ticks \
    /sys/class/thermal/thermal_zone44/temp \
    /sys/class/drm/card0-DSI-1/dpms \
    /sys/class/backlight/panel0-backlight/actual_brightness; do
    if grep -qxF "$needle" "$WORK/strings.txt"; then
        echo "PASS  $needle"
    else
        echo "FAIL  $needle missing from binary"
        fail=1
    fi
done

echo
echo "== forbidden MTK / Transsion / Treble-violation strings =="
for bad in \
    13000000.mali \
    mtk-dvfsrc-devfreq \
    helio-dvfsrc \
    /sys/kernel/fpsgo \
    /proc/mtk_mali \
    /sys/module/ged \
    sched-avg/over_util \
    thermal_zone5 \
    cooling_device14 \
    cooling_device15 \
    cooling_device16 \
    dumpsys \
    popen \
    persist.sys. \
    /system/bin/service \
    urcc_x6739; do
    if grep -qF "$bad" "$WORK/strings.txt"; then
        echo "FAIL  forbidden string still present: $bad"
        fail=1
    else
        echo "PASS  absent: $bad"
    fi
done

echo
if [ "$fail" -eq 0 ]; then
    echo "ALL CHECKS PASSED"
else
    echo "SOME CHECKS FAILED"
fi
exit "$fail"
