package vendor.oplus.hardware.urcc;

import vendor.oplus.hardware.urcc.IUrccCallback;
import vendor.oplus.hardware.urcc.UrccRequestData;

// UrccRequestParcel — request envelope sent by UAH/URCC clients.
// Verified exact wire field order and nullability against ColorOS 17 donor
// UrccRequestParcel::{readFromParcel,writeToParcel}.
@VintfStability
parcelable UrccRequestParcel {
    int type;
    UrccRequestData[] mUrccRequestData;
    boolean screenoff_support;
    int prio;
    int callingPID;
    int callingUID;
    long duration;
    @nullable String[] mParams;
    int handle;
    @nullable IUrccCallback urccCallback;
    @nullable String pkgName;
    @nullable String identity;
    @nullable byte[] otherData;
}
