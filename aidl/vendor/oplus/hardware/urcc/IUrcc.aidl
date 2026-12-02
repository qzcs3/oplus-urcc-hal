package vendor.oplus.hardware.urcc;

import vendor.oplus.hardware.urcc.IUrccCallback;
import vendor.oplus.hardware.urcc.UrccRequestData;
import vendor.oplus.hardware.urcc.UrccRequestParcel;

// IUrcc — OPlus Unified Resource Control / Coordination (ColorOS 17 AIDL V1).
//
// Interface version: 1
// Interface hash:    cae43655eaf0af39cbb6d273c5e2206eebe33a10
//
// Transaction order (1..14, verified against ColorOS 17 donor V1-ndk.so):
//   1 urccInit                        8 urccPropertySet
//   2 urccResCtlRequest               9 urccThermalListeningRegister
//   3 urccResCtlRelease              10 urccThermalListeningUnRegister
//   4 urccResStateRequest            11 uahNotifyExt
//   5 urccResListeningRegister       12 setRelatedSysInfo
//   6 urccResListeningUnRegister     13 urccRuleCtl
//   7 urccPropertyGet                14 uahResCtlRequestBypass (oneway)
@VintfStability
interface IUrcc {
    void urccInit();

    int urccResCtlRequest(in UrccRequestParcel request);

    int urccResCtlRelease(int handle);

    UrccRequestData[] urccResStateRequest(in UrccRequestParcel request);

    int urccResListeningRegister(in UrccRequestParcel request, in @nullable IUrccCallback callback);

    int urccResListeningUnRegister(int handle);

    String urccPropertyGet(String key);

    int urccPropertySet(String key, String value);

    int urccThermalListeningRegister(in int[] types, in @nullable IUrccCallback callback);

    int urccThermalListeningUnRegister(int handle);

    int uahNotifyExt(int src, int type, in int[] data);

    int setRelatedSysInfo(int type, in byte[] info);

    int urccRuleCtl(int type, int rule, in UrccRequestData[] data);

    oneway void uahResCtlRequestBypass(in UrccRequestParcel request);
}
