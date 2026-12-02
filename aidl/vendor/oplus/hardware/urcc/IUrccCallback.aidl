package vendor.oplus.hardware.urcc;

import vendor.oplus.hardware.urcc.UrccRequestData;

// IUrccCallback — asynchronous callback for URCC resource and thermal samples.
// Verified oneway (FLAG_ONEWAY | FLAG_PRIVATE_LOCAL = 0x10000001) and
// @VintfStability against ColorOS 17 donor vendor.oplus.hardware.urcc-V1-ndk.so.
@VintfStability
oneway interface IUrccCallback {
    void onCallback(in UrccRequestData[] data);
}
