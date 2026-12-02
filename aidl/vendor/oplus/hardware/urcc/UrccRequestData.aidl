package vendor.oplus.hardware.urcc;

// UrccRequestData — one resource state or control entry.
// Verified exact wire field order and nullability against ColorOS 17 donor
// UrccRequestData::{readFromParcel,writeToParcel}.
@VintfStability
parcelable UrccRequestData {
    int res_Id;
    int event_Id;
    @nullable String res_Value;
    @nullable String res_Path;
    @nullable String desc;
}
