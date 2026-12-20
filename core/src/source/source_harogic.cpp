// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Native driver for Harogic's real-time spectrum analysers (SAE-90 / E90, SAM, NX, TRX families) as receivers, through Harogic's HTRA API
// (libhtraapi.so on Linux, htra_api.dll on Windows; the library of SAStudio 4). OnAir does not ship it: the user installs Harogic's API
// (build and install it from the vendor's package; on Linux it lives in /opt/htraapi), and the library is loaded at run time
// (native_common.h). The functions and structures used are declared in htra_api_min.h. docs/HAROGIC.md
//
// The analyser is used as an IQ receiver: IQS mode ("time domain stream"), its converter's rate divided by an integer decimation factor,
// int16 I/Q at the input's own calibration (IQS_ScaleToV volts per count). OnAir takes the smallest rate at or above the one the mode asks
// for: decimation = floor(native rate / asked rate), so a DVB-T2 channel that wants 18.3 Msps runs at 20.48 Msps rather than 17.55.
// The gain slider sets the reference level, 0 dB = 0 dBm and each dB more is 1 dB lower, and the samples are scaled so that a signal at
// the reference level is 1.0 (the same convention as the Tektronix RSA driver).
//
// Written from Harogic's API header and the SAStudio 4 profile; tried on a real SAE-90 under Linux (FM broadcast decoded, open/close
// and retune cycles repeat). The Windows DLL (htra_api.dll, API 0.55.63) has the same structure layouts and enumerator values and
// exports the functions this driver loads.
#include "native_common.h"
#include "htra_api_min.h"
#include <filesystem>
#include <fstream>

namespace dect2 {
namespace native {

namespace hg = dect2::harogic;

namespace {

constexpr double kNativeRateFallback = 122.88e6;   // the native IQ rate SAStudio 4 records in its profile for an SAE-90
constexpr double kRefTopDbm = 0;                  // gain 0 dB = this reference level
constexpr double kGainMaxDb = 100;                // down to -100 dBm
constexpr double kZeroDbmAmp = 0.22360679774997896;   // sqrt(0.05): 0 dBm into 50 ohm
constexpr int kMaxDevices = 16;
constexpr uint32_t kBusTimeoutMs = 500;           // one IQS_GetIQStream wait, so that a stop never hangs for long
#if defined(_WIN32)
constexpr const char* kMissingMsg =
    "Harogic HTRA API is not installed: the SAE-90 and the other Harogic analysers need Harogic's htra_api.dll (the HTRA_API package, also "
    "shipped with SAStudio 4). Put htra_api.dll and the DLLs it needs (libliquid.dll, vcomp140.dll, vcruntime140.dll) next to OnAir, or set "
    "ONAIR_HTRA_DIR to the folder that holds htra_api.dll, then restart OnAir. docs/HAROGIC.md";
#else
constexpr const char* kMissingMsg =
    "Harogic HTRA API is not installed: the SAE-90 and the other Harogic analysers need Harogic's libhtraapi (it comes with SAStudio 4 and "
    "its Linux driver package, usually in /opt/htraapi). Install it, then restart OnAir. docs/HAROGIC.md";
#endif

double ampForDbm(double dbm) { return kZeroDbmAmp * std::pow(10.0, dbm / 20.0); }
std::string mhz(double hz) { char b[40]; snprintf(b, sizeof b, "%.6g MHz", hz / 1e6); return b; }

// Where the Harogic API is installed. ONAIR_HTRA_DIR: a folder that holds the library (the tests use DECT2_NATIVE_LIBDIR instead).
#if defined(_WIN32)
constexpr const char* kLibFile = "htra_api.dll";   // the vendor's name on Windows (SAStudio 4's bin and HTRA_API\x64\htra_api)
constexpr const char* kWinLibNames[] = {"htra_api.dll", "htraapi.dll"};   // the second name: older packages and some builds
constexpr char kSep = '\\';
#elif defined(__APPLE__)
constexpr const char* kLibFile = "libhtraapi.dylib";
constexpr char kSep = '/';
#else
constexpr const char* kLibFile = "libhtraapi.so";
constexpr char kSep = '/';
#endif

std::vector<std::string> htraLibNames() {
    std::vector<std::string> v;
    if (const char* e = getenv("ONAIR_HTRA_DIR")) if (*e) {
#if defined(_WIN32)
        for (const char* w : kWinLibNames) v.push_back(std::string(e) + kSep + w);
#else
        v.push_back(std::string(e) + kSep + kLibFile);
#endif
    }
#ifndef _WIN32
    // the layout of Harogic's Linux package: /opt/htraapi/lib/<arch>/libhtraapi.so
    for (const char* arch : {"x86_64", "aarch64", "armv7"})
        for (const char* base : {"/opt/htraapi/lib/", "/opt/htraapi/lib64/"}) v.push_back(std::string(base) + arch + kSep + kLibFile);
    for (const char* dir : {"/opt/htraapi/lib", "/opt/htraapi/lib64", "/usr/local/lib", "/usr/lib", "/usr/lib/x86_64-linux-gnu",
                            "/usr/lib/aarch64-linux-gnu", "/usr/lib/arm-linux-gnueabihf"})
        v.push_back(std::string(dir) + kSep + kLibFile);
#endif
#if defined(_WIN32)
    for (const auto& n : libNames("htraapi", {}, {"htra_api.dll", "htraapi.dll"})) v.push_back(n);
#else
    for (const auto& n : libNames("htraapi", {".0"}, {})) v.push_back(n);
#endif
    return v;
}

// The API has no error-string function: the codes below are the ones of htra_api.h (API 0.55), grouped the way the header describes them
std::string errorText(hg::Status s) {
    const char* t = nullptr;
    switch (s) {
    case hg::kNoError: return "no error";
    case -1: t = "the bus did not open (the driver is not installed, or the udev rule is missing)"; break;
    case -3: t = "the RF amplitude calibration file is missing"; break;
    case -4: t = "the IF amplitude calibration file is missing"; break;
    case -5: t = "the device configuration file is missing"; break;
    case -6: t = "the device specification file is missing"; break;
    case -7: t = "the configuration policy was not taken"; break;
    case -8: t = "bus transmission error"; break;
    case -9: t = "bus data error (a configuration conflict, or interference on the cable)"; break;
    case hg::kWarningBusTimeout: t = "the device did not answer in time (or no trigger came)"; break;
    case -11: t = "the configuration was not delivered over the bus"; break;
    case hg::kWarningIfOverflow: t = "the IF is saturated: the reference level is too low for this signal"; break;
    case hg::kWarningReconfigure: t = "the temperature moved since the last configuration: configure again"; break;
    case hg::kWarningClockUnlockedSys: t = "the system clock is out of lock"; break;
    case hg::kWarningClockUnlockedAdc: t = "the ADC clock is out of lock"; break;
    case hg::kWarningClockUnlockedIfLo: t = "the receive IF local oscillator is out of lock"; break;
    case hg::kWarningClockUnlockedRfLo: t = "the receive RF local oscillator is out of lock"; break;
    case hg::kErrorAdcState: t = "the ADC status is incorrect"; break;
    case -45: t = "a query result does not match what was set"; break;
    case -47: t = "a hardware option the configuration needs is missing"; break;
    case -48: t = "the cable loss file is missing"; break;
    case hg::kErrorParamOutOfRange: t = "a parameter is out of range"; break;
    case hg::kErrorFunctionInternal: t = "internal error of the library"; break;
    case hg::kErrorDecimateOutOfRange: t = "the decimation factor is out of range (1 to 65536)"; break;
    case hg::kErrorIqsDataFormat: t = "the IQ sample format is not supported"; break;
    case hg::kErrorNoDevice: t = "no device exists"; break;
    case 10069: t = "the device to reconfigure was not found"; break;
    case 10060: t = "the network device did not answer"; break;
    case 10054: t = "the network device disconnected"; break;
    case 10079: t = "incorrect device information"; break;
    default: break;
    }
    char b[64];
    if (t) snprintf(b, sizeof b, " (%d)", s);
    else snprintf(b, sizeof b, "HTRA API status %d", s);
    return t ? std::string(t) + b : std::string(b);
}

// The API treats the codes from -10 to -48 (and -100, -203, -204) as warnings: the call may go on and the data may still be valid
bool isWarning(hg::Status s) {
    return s == hg::kWarningBusTimeout || s == hg::kWarningIfOverflow || s == hg::kWarningReconfigure ||
           (s <= -15 && s >= -19) || (s <= -33 && s >= -48) || s == -100 || s == -203 || s == -204;
}

const char* modelName(uint16_t code) {
    // the model codes of SAStudio 4's configuration/device_info.xml (API 0.55); the E90 is the platform of the SAE-90
    switch (code) {
    case 10: return "SAE-90 (E90 R0)";
    case 11: return "SAE-90 (E90 R1)";
    case 12: return "SAE-90 (E90 R2)";
    case 13: return "SAE-90 (E90 R3)";
    case 14: return "SAE-90 (E90 R4)";
    case 15: return "N90 R0";
    case 20: return "E200 R0";
    case 21: return "E200 R1";
    case 22: return "E200 R2";
    case 23: return "E200 R3";
    case 24: return "E200 R4";
    case 33: return "TRX60 R3";
    case 53: return "N60 R4";
    case 54: return "M60 R4";
    case 55: return "N45 R4";
    case 56: return "M80 R5";
    case 57: return "M60 R5";
    case 58: return "N60 R5";
    case 59: return "N45 R5";
    case 60: return "E310 R0";
    case 61: return "E310 R1";
    case 65: return "N45 R6";
    case 66: return "N60 R6";
    case 67: return "N90 R0";
    case 70: return "E330 R0";
    case 80: return "TX90 R0";
    case 90: return "N400 R0";
    case 91: return "N400 R1";
    case 92: return "N400 R2";
    case 93: return "N150 R1";
    case 94: return "N400 R2";
    case 95: return "N400 R3";
    default: return nullptr;
    }
}

// The folder of this program: Harogic's library reads its calibration files from "<program folder>/CalFile/" (it does not look at the
// working directory or at its own folder). Taken from the operating system, not from argv[0], so a symlink to OnAir still finds them.
std::string programDir() {
#ifdef _WIN32
    char path[MAX_PATH * 2] = {0};
    if (!GetModuleFileNameA(nullptr, path, (DWORD)sizeof path - 1)) return {};
    const std::string p = path;
#elif defined(__APPLE__)
    char path[4096];
    uint32_t size = sizeof path;
    if (_NSGetExecutablePath(path, &size) != 0) return {};
    const std::string p = path;
#else
    char path[4096];
    const ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n <= 0) return {};
    path[n] = 0;
    const std::string p = path;
#endif
    const size_t cut = p.find_last_of("/\\");
    return cut == std::string::npos ? std::string() : p.substr(0, cut);
}

// A folder that holds calibration files ("<model>_<uid>_rfacal.txt")
bool hasCalFiles(const std::string& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) return false;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.path().filename().string().find("_rfacal.txt") != std::string::npos) return true;
    return false;
}

// Makes sure "<program folder>/CalFile" is there before the library is asked to open the analyser: a link (or a copy, where a link needs
// privileges) to a folder that has the files. ONAIR_HTRA_CAL_DIR names such a folder; ONAIR_HTRA_DIR/CalFile and the library's own
// CalFile are tried too. Returns false with a message the user can act on.
bool ensureCalDir(const std::string& libDir, std::string& err) {
    namespace fs = std::filesystem;
    const std::string exe = programDir();
    if (exe.empty()) return true;   // cannot tell: let the library try
    const fs::path dst = fs::path(exe) / "CalFile";
    std::error_code ec;
    if (fs::exists(dst, ec)) return true;
    std::vector<std::string> srcs;
    if (const char* e = getenv("ONAIR_HTRA_CAL_DIR")) if (*e) srcs.push_back(e);
    if (const char* e = getenv("ONAIR_HTRA_DIR")) if (*e) srcs.push_back(std::string(e) + "/CalFile");
    if (!libDir.empty()) srcs.push_back(libDir + "/CalFile");
#ifndef _WIN32
    srcs.push_back("/opt/htraapi/CalFile");
#endif
    for (const auto& src : srcs) {
        if (!hasCalFiles(src)) continue;
        ec.clear();
#ifdef _WIN32
        fs::copy(src, dst, fs::copy_options::recursive, ec);   // a directory link needs a privilege the user may not have
#else
        fs::create_directory_symlink(src, dst, ec);
        if (ec) { ec.clear(); fs::copy(src, dst, fs::copy_options::recursive, ec); }
#endif
        if (!ec) { fprintf(stderr, "Harogic: calibration files: %s -> %s\n", src.c_str(), dst.c_str()); fflush(stderr); return true; }
    }
    err = "Harogic: the analyser's calibration files are not next to the program: Harogic's library reads them from " + dst.string() +
          " and nowhere else. Copy the CalFile folder from SAStudio (or from the device's package) there, or set ONAIR_HTRA_CAL_DIR to the "
          "folder that holds them and start OnAir again. docs/HAROGIC.md";
    return false;
}

hg::BootProfile_TypeDef bootProfile() {
    hg::BootProfile_TypeDef b{};
    b.PhysicalInterface = hg::USB;
    b.DevicePowerSupply = hg::USBPortAndPowerPort;
    b.ETH_IPVersion = hg::IPv4;
    b.ETH_ReadTimeOut = 2000;
    return b;
}

// The library, loaded once. It talks to one device at a time from this program, so its calls take turns under `mu` and the open device
// is kept here.
struct HtraApi {
    hg::GetApiVersionFn GetApiVersion = nullptr;
    hg::DeviceOpenFn DeviceOpen = nullptr;
    hg::DeviceCloseFn DeviceClose = nullptr;
    hg::DeviceQueryWithBusFn QueryWithBus = nullptr;
    hg::IqsProfileDeInitFn ProfileDeInit = nullptr;
    hg::IqsConfigurationFn Configure = nullptr;
    hg::IqsGetStreamFn GetStream = nullptr;
    hg::DeviceVoidFn BusTriggerStart = nullptr;
    hg::DeviceVoidFn BusTriggerStop = nullptr;

    bool ok = false;
    std::mutex mu;               // every call of the library, and the fields below
    void* dev = nullptr;         // the open device
    std::string opened;          // its UID as text ("" when none)
    int apiVersion = 0;
    std::vector<DeviceInfo> known;   // the last list: it stands while a device is open
    std::map<uint64_t, int> indexOfUid;   // (mu) the bus index of each UID, from the last scan
    DynLib lib;

    HtraApi() {
        if (nativeDisabled()) return;
        if (!load()) return;
        ok = lib.get(DeviceOpen, "Device_Open") && lib.get(DeviceClose, "Device_Close") &&
             lib.get(ProfileDeInit, "IQS_ProfileDeInit") && lib.get(Configure, "IQS_Configuration") &&
             lib.get(GetStream, "IQS_GetIQStream_PM1") && lib.get(QueryWithBus, "Device_QueryDeviceInfoWithBus") &&
             lib.get(BusTriggerStart, "IQS_BusTriggerStart") && lib.get(BusTriggerStop, "IQS_BusTriggerStop");
        lib.opt(GetApiVersion, "Get_APIVersion");
        if (ok && GetApiVersion) apiVersion = GetApiVersion();
    }

    // (mu) the devices on the bus: {UID, model, hardware}, in the library's order. The bus index of each UID is remembered: asking the
    // library twice for the same device before opening it (once for the list, once to find its index) left it in a state in which
    // IQS_Configuration crashes inside the library's own thread on an SAE-90, so the index from this scan is used to open it.
    std::vector<std::pair<uint64_t, hg::DeviceInfo_TypeDef>> scan() {
        std::vector<std::pair<uint64_t, hg::DeviceInfo_TypeDef>> v;
        const hg::BootProfile_TypeDef boot = bootProfile();
        for (int i = 0; i < kMaxDevices; i++) {
            hg::BootInfo_TypeDef bi{};
            const hg::Status s = QueryWithBus(i, &boot, &bi);
            if (s != hg::kNoError) break;   // no more devices (the API has no count)
            if (bi.DeviceInfo.DeviceUID == 0) break;
            indexOfUid[bi.DeviceInfo.DeviceUID] = i;
            v.push_back({bi.DeviceInfo.DeviceUID, bi.DeviceInfo});
        }
        return v;
    }
    // (mu) the index of UID on the bus, -1 when it is not there
    int indexOf(uint64_t uid) {
        const hg::BootProfile_TypeDef boot = bootProfile();
        for (int i = 0; i < kMaxDevices; i++) {
            hg::BootInfo_TypeDef bi{};
            if (QueryWithBus(i, &boot, &bi) != hg::kNoError) return -1;
            if (bi.DeviceInfo.DeviceUID == uid) return i;
            if (bi.DeviceInfo.DeviceUID == 0) return -1;
        }
        return -1;
    }
    // (mu) opens the device with this UID unless it already is the open one
    bool open(uint64_t uid, std::string& err) {
        const std::string id = std::to_string(uid);
        if (dev && opened == id) return true;
        if (dev) { err = "Harogic: this program already has another analyser open"; return false; }
        auto it = indexOfUid.find(uid);
        const bool fromScan = it != indexOfUid.end();
        int index = fromScan ? it->second : indexOf(uid);
        if (index < 0) { err = "Harogic analyser " + id + " not found (unplugged, or in use by SAStudio?)"; openFailure = OpenFailure::Retry; return false; }
        std::string calErr;
        const size_t cut = lib.path.find_last_of("/\\");
        if (!ensureCalDir(cut == std::string::npos ? std::string() : lib.path.substr(0, cut), calErr)) {
            err = calErr;
            openFailure = OpenFailure::Final;
            return false;
        }
        const hg::BootProfile_TypeDef boot = bootProfile();
        hg::BootInfo_TypeDef bi{};
        void* d = nullptr;
        hg::Status s = DeviceOpen(&d, index, &boot, &bi);
        if ((s != hg::kNoError || !d) && fromScan) {   // the bus order changed since the list was taken: look the device up again
            scan();
            auto it2 = indexOfUid.find(uid);
            if (it2 != indexOfUid.end() && it2->second != index) {
                index = it2->second;
                s = DeviceOpen(&d, index, &boot, &bi);
            }
        }
        if (s != hg::kNoError || !d) {
            err = "Harogic: the analyser did not open: " + errorText(s);
            if (s == -3 || s == -4 || s == -5 || s == -6 || s == -48)
                err += "; the files belong in " + (programDir().empty() ? std::string("the CalFile folder next to the program") : programDir() + "/CalFile") + " (docs/HAROGIC.md)";
            openFailure = (s == -1 || s == hg::kErrorNoDevice) ? OpenFailure::Retry : OpenFailure::Final;
            return false;
        }
        dev = d;
        opened = id;
        fprintf(stderr, "Harogic: opened %s (UID %s, model %u, hardware %u, MCU %u, FPGA %u, API %d.%d.%d)\n", modelName(bi.DeviceInfo.Model) ? modelName(bi.DeviceInfo.Model) : "model",
                id.c_str(), (unsigned)bi.DeviceInfo.Model, (unsigned)bi.DeviceInfo.HardwareVersion, bi.DeviceInfo.MFWVersion, bi.DeviceInfo.FFWVersion,
                (apiVersion >> 16) & 0xff, (apiVersion >> 8) & 0xff, apiVersion & 0xff);
        for (int k = 0; k < bi.Errors && k < 7; k++) fprintf(stderr, "Harogic: start-up error %s\n", errorText(bi.ErrorCodes[k]).c_str());
        for (int k = 0; k < bi.Warnings && k < 7; k++) fprintf(stderr, "Harogic: start-up warning %s\n", errorText(bi.WarningCodes[k]).c_str());
        fflush(stderr);
        // The library starts its own USB and resampling threads here; configuring the stream in the same millisecond races them, and its
        // thread then crashes inside IQS_Configuration (seen on an SAE-90). 100 ms of settling removes it (50 was enough in the tests).
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        openFailure = OpenFailure::Unknown;
        return true;
    }
    // (mu) closes the device; safe twice
    void close() {
        if (!dev) return;
        const hg::Status s = DeviceClose(&dev);
        if (s != hg::kNoError) fprintf(stderr, "Harogic: the device did not close cleanly: %s\n", errorText(s).c_str());
        dev = nullptr;
        opened.clear();
    }

    // how the last open failed, for NativeSource's retry decision
    enum class OpenFailure { Unknown, Retry, Final };
    OpenFailure openFailure = OpenFailure::Unknown;

private:
    bool load() {
        if (getenv("DECT2_NATIVE_LIBDIR")) return lib.open(htraLibNames());   // tests: the fake library
        if (!lib.open(htraLibNames())) return false;
        fprintf(stderr, "Harogic: HTRA API library %s\n", lib.path.c_str());
        fflush(stderr);
        return true;
    }
};
HtraApi& htraApi() { static HtraApi a; return a; }

std::vector<RadioSetting> harogicSettings() {
    std::vector<RadioSetting> v = {ppmSetting(0.01)};
    v.push_back(choiceSetting("ifbw", "Analogue IF bandwidth",
                              "The analyser's own IF filter. Auto leaves it at the widest (80 or 100 MHz, by model); 40 MHz narrows it, which "
                              "keeps strong signals further away out of the stream.",
                              {"auto", "40MHz"}, {"Auto", "40 MHz"}, "auto"));
    v.push_back(choiceSetting("preamp", "Preamplifier", "Auto: the analyser decides. Off: forced off (for very strong signals).",
                              {"auto", "off"}, {"Auto", "Off"}, "auto"));
    v.push_back(choiceSetting("dcc", "DC removal",
                              "Off keeps the signal at 0 Hz, which decoders of signals near the centre need (OnAir removes the DC spike itself). "
                              "High-pass is the analyser's own filter, which cuts everything from DC to about 100 kHz.",
                              {"off", "highpass"}, {"Off", "High-pass"}, "off"));
    v.push_back(choiceSetting("qdc", "IQ correction", "Auto: the analyser corrects its own amplitude and phase mismatch at every configuration. "
                              "Off: no correction. Manual is not offered.",
                              {"off", "auto"}, {"Off", "Auto"}, "off"));
    v.push_back(choiceSetting("clock", "Reference clock", "Internal: the analyser's own 10 MHz. External: the 10 MHz input; it falls back to "
                              "the internal clock when the external one is not locked.",
                              {"internal", "external"}, {"Internal", "External"}, "internal"));
    v.push_back(choiceSetting("gainmode", "Gain strategy", "Low noise: more gain, better for weak signals. High linearity: less distortion with "
                              "strong signals.",
                              {"lownoise", "linearity"}, {"Low noise", "High linearity"}, "lownoise"));
    RadioSetting atten;
    atten.type = RadioSetting::Number;
    atten.key = "atten";
    atten.label = "Attenuator";
    atten.help = "-1: the analyser sets the attenuation itself from the reference level (the gain slider). 0 to 30 dB: fixed attenuation, added "
                 "to the level.";
    atten.minV = -1; atten.maxV = 30; atten.step = 1; atten.unit = "dB"; atten.def = "-1";
    v.push_back(atten);
    return v;
}

// The reference level a setting asks for (the gain slider)
double refOf(const TuneSettings& s) { return kRefTopDbm - std::clamp(s.gainDb, 0.0, kGainMaxDb); }

class HarogicSource : public NativeSource {
public:
    explicit HarogicSource(uint64_t uid) : uid_(uid) {}
    ~HarogicSource() override { stop(); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        auto& api = htraApi();
        if (!api.ok) { err = kMissingMsg; openFailure_ = OpenFailure::Final; return false; }
        std::lock_guard<std::mutex> lk(api.mu);
        if (api.dev && api.opened != std::to_string(uid_)) {
            err = "Harogic: the analyser is already in use in this program";
            openFailure_ = OpenFailure::Final;
            return false;
        }
        if (!api.open(uid_, err)) { openFailure_ = toOpenFailure(api.openFailure); return false; }
        mine_ = true;
        if (!setUp(s, err)) { api.close(); mine_ = false; return false; }
        return true;
    }

    bool configure(const TuneSettings& s, std::string& err, bool /*live*/) override {
        auto& api = htraApi();
        std::lock_guard<std::mutex> lk(api.mu);
        if (!mine_) return false;
        // IQS_Configuration stops the acquisition, applies the settings and starts it again; the stream thread waits on api.mu meanwhile,
        // so the packet after this call is the first one with the new settings
        return setUp(s, err);
    }

    void closeDevice() override {
        auto& api = htraApi();
        std::lock_guard<std::mutex> lk(api.mu);
        if (mine_ && triggered_ && api.dev) api.BusTriggerStop(&api.dev);
        triggered_ = false;
        api.close();
        mine_ = false;
        firstPacket_ = false;
    }

    bool waitForStreamStart(std::string& err) override {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < end) {
            if (firstPacket_) return true;
            if (!run_) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        err = "Harogic: the analyser is configured but no samples arrived within 5 s (a free-run IQ stream should start at once)";
        return false;
    }

    void streamLoop() override {
        auto& api = htraApi();
        hg::IQStream_TypeDef st{};
        uint32_t said = 0;
        while (run_) {
            hg::Status s;
            {
                std::lock_guard<std::mutex> lk(api.mu);
                if (!mine_ || !api.dev) return;
                memset(&st, 0, sizeof st);
                s = api.GetStream(&api.dev, &st);
            }
            // a warning may still carry valid samples; a timeout carries none
            const bool noData = s == hg::kWarningBusTimeout;
            if (s != hg::kNoError && !isWarning(s)) {
                if (run_) { fprintf(stderr, "Harogic: the IQ stream ended: %s\n", errorText(s).c_str()); fflush(stderr); }
                return;   // NativeSource opens the analyser again every second until it is back
            }
            const size_t bytes = st.IQS_StreamInfo.PacketDataSize;
            if (noData || !st.AlternIQStream || bytes < 4) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            const size_t n = bytes / 4;   // int16 I and Q
            conv_.resize(n);
            // a count times IQS_ScaleToV is volts; a signal at the reference level becomes 1.0
            const float k = st.IQS_ScaleToV > 0 ? (float)(st.IQS_ScaleToV / ampForDbm(refSet_)) : (scale_ > 0 ? scale_ : 1.f);
            scale_ = k;
            const int16_t* iq = static_cast<const int16_t*>(st.AlternIQStream);
            for (size_t i = 0; i < n; i++) conv_[i] = cf32(iq[2 * i] * k, iq[2 * i + 1] * k);
            scrubNonFinite(conv_.data(), conv_.size());
            push(conv_.data(), conv_.size());
            firstPacket_ = true;
            if (st.DeviceState.IFOverflow) overflow_ = true;
            // the per-packet and per-start warnings are said once each, on stderr (the log); the level meter shows overloads
            if (s == hg::kWarningReconfigure || (s < 0 && !(said & 1u << 1))) {
                said |= 1u << 1;
                fprintf(stderr, "Harogic: %s\n", errorText(s).c_str());
                fflush(stderr);
            }
        }
    }

    std::string statusNote() const override {
        return overflow_ ? "the analyser's IF is overfilled: the reference level is too low for this signal (lower the gain)" : std::string();
    }

private:
    static OpenFailure toOpenFailure(HtraApi::OpenFailure f) {
        return f == HtraApi::OpenFailure::Retry ? OpenFailure::Retry : f == HtraApi::OpenFailure::Final ? OpenFailure::Final : OpenFailure::Unknown;
    }
    // (api.mu) the stream configuration: decimation for the rate, then frequency and reference level
    bool setUp(const TuneSettings& s, std::string& err) {
        auto& api = htraApi();
        hg::IQS_Profile_TypeDef p{};
        api.ProfileDeInit(&api.dev, &p);
        double native = p.NativeIQSampleRate_SPS;
        if (!(native > 1e6) || native > 1e9) {
            if (native > 0) fprintf(stderr, "Harogic: the analyser reports a native IQ rate of %.6g sps; using %.6g\n", native, kNativeRateFallback);
            native = kNativeRateFallback;
        }
        const double want = s.sampleRate > 0 ? s.sampleRate : 8e6;
        // the smallest rate at or above what was asked for: a larger decimation makes the rate lower
        double dec = std::floor(native / want);
        if (dec < 1) dec = 1;
        if (dec > 65536) dec = 65536;
        p.DecimateFactor = (uint32_t)dec;
        p.NativeIQSampleRate_SPS = native;
        p.CenterFreq_Hz = ppmCorrectedHz(std::max(s.centerHz, 0.0), radioPpm(s));
        const double ref = refOf(s);
        p.RefLevel_dBm = ref;
        // continuous IQ: adaptive packets, started by a bus trigger (the vendor's IQS example does the same; free-run does not
        // deliver a continuous stream)
        p.TriggerSource = hg::Bus;
        p.TriggerMode = hg::Adaptive;
        p.TriggerEdge = hg::RisingEdge;
        p.TriggerLength = 0;
        p.EnableReTrigger = 0;
        p.TriggerOutMode = hg::TriggerOutNone;
        p.TriggerOutPulsePolarity = hg::Positive;
        p.TriggerTimerSync = hg::NoneSync;
        p.BusTimeout_ms = kBusTimeoutMs;
        p.DataFormat = hg::Complex16bit;
        p.RxPort = hg::ExternalPort;
        p.Preamplifier = radioOption(s, "preamp", "auto") == "off" ? hg::ForcedOff : hg::AutoOn;
        p.GainStrategy = radioOption(s, "gainmode", "lownoise") == "linearity" ? hg::HighLinearityPreferred : hg::LowNoisePreferred;
        p.AnalogIFBWGrade = radioOption(s, "ifbw", "auto") == "40MHz" ? 1 : 0;
        p.DCCancelerMode = radioOption(s, "dcc", "off") == "highpass" ? hg::DCCHighPassFilterMode : hg::DCCOff;
        p.QDCMode = radioOption(s, "qdc", "off") == "auto" ? hg::QDCAutoMode : hg::QDCOff;
        p.ReferenceClockSource = radioOption(s, "clock", "internal") == "external" ? hg::ReferenceClockSource_External : hg::ReferenceClockSource_Internal;
        p.ReferenceClockFrequency = 10e6;
        p.EnableReferenceClockOut = 0;
        p.SystemClockSource = hg::SystemClockSource_Internal;
        p.ExternalSystemClockFrequency = 0;
        p.EnableIFAGC = 0;
        p.EnableDebugMode = 0;
        p.LOOptimization = hg::LOOpt_Auto;
        const double atten = radioNumber(s, "atten", -1);
        p.Atten = (int8_t)std::clamp((int)std::lround(atten), -1, 30);
        p.IFGainGrade = 0;
        p.DCCIOffset = 0;
        p.DCCQOffset = 0;
        p.QDCIGain = 1; p.QDCQGain = 1; p.QDCPhaseComp = 0;

        hg::IQS_Profile_TypeDef out{};
        hg::IQS_StreamInfo_TypeDef info{};
        // A configuration while the analyser is still acquiring crashes the library's receive thread on an SAE-90: the bus trigger is
        // stopped first and the acquisition settled, as SAStudio does between measurements.
        if (triggered_ && api.dev) {
            api.BusTriggerStop(&api.dev);
            triggered_ = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        const hg::Status st = api.Configure(&api.dev, &p, &out, &info);
        if (st != hg::kNoError && !isWarning(st)) {
            err = "Harogic: the configuration was refused: " + errorText(st);
            return false;
        }
        // IQS_Configuration stops the acquisition, so every configuration is followed by a start (as SAStudio does). Starting it from
        // this thread and reading it from the stream thread is what the SAE-90 was stable with; a start with nobody reading does not
        // survive, which is why the trigger is never left running while the stream thread is not.
        const hg::Status bs = api.BusTriggerStart(&api.dev);
        if (bs != hg::kNoError) {
            err = "Harogic: the stream did not start: " + errorText(bs);
            return false;
        }
        triggered_ = true;
        rate_ = info.IQSampleRate > 0 ? info.IQSampleRate : native / dec;
        requested_ = s.sampleRate;
        checkRate(s.sampleRate, err);
        refSet_ = ref;
        overflow_ = false;
        firstPacket_ = false;
        fprintf(stderr, "Harogic: streams at %.6g Msps (decimation %u of %.6g, bandwidth %.6g MHz, reference level %.1f dBm)\n",
                rate_ / 1e6, (unsigned)std::lround(rate_ > 0 ? native / rate_ : dec), native / 1e6, info.Bandwidth / 1e6, ref);
        fflush(stderr);
        return true;
    }

    uint64_t uid_ = 0;
    bool mine_ = false;             // (api.mu) this source has the analyser open
    bool triggered_ = false;        // (api.mu) the bus trigger runs
    std::atomic<bool> firstPacket_{false};
    std::atomic<bool> overflow_{false};
    float scale_ = 1;               // (api.mu) counts -> 1.0 at the reference level, from the last packet
    double refSet_ = 1e9;           // (api.mu) the reference level the analyser runs with
};

} // namespace

// ------------------------------------------------------------------ the list

void listHarogic(std::vector<DeviceInfo>& out) {
    auto& api = htraApi();
    if (!api.ok) return;
    std::lock_guard<std::mutex> lk(api.mu);
    // the library is not asked to scan while a device is open: the last list stands
    if (api.dev && !api.known.empty()) { for (const auto& d : api.known) out.push_back(d); return; }
    std::vector<DeviceInfo> list;
    for (const auto& dev : api.scan()) {
        const uint64_t uid = dev.first;
        const hg::DeviceInfo_TypeDef& di = dev.second;
        const char* model = modelName(di.Model);
        DeviceInfo d;
        d.kind = DeviceInfo::Native;
        d.board = "harogic";
        d.serial = std::to_string(uid);
        d.nativeArgs = d.serial;
        const std::string modelText = model ? model : "model " + std::to_string(di.Model);
        d.name = "Harogic " + modelText + " " + d.serial + " (experimental)";
        // IQS streams its converter's rate divided by 1 ... 65536
        d.maxRateHz = kNativeRateFallback;
        d.minRateHz = kNativeRateFallback / 65536.0;
        d.gainMinDb = 0;
        d.gainMaxDb = kGainMaxDb;
        d.gainNote = "Harogic: the gain sets the reference level, 0 dB = 0 dBm, each dB more is 1 dB lower (100 dB = -100 dBm); "
                     "the samples are scaled so that a signal at the reference level is 1.0";
        d.settings = harogicSettings();
        list.push_back(d);
    }
    static size_t logged = (size_t)-1;
    if (list.size() != logged) {
        logged = list.size();
        fprintf(stderr, "Harogic: the HTRA API lists %zu analyser(s)\n", list.size());
        fflush(stderr);
    }
    api.known = list;
    for (const auto& d : list) out.push_back(d);
}

std::unique_ptr<IqSource> makeHarogic(const DeviceInfo& d) {
    if (d.nativeArgs.empty()) return nullptr;
    char* end = nullptr;
    const unsigned long long uid = strtoull(d.nativeArgs.c_str(), &end, 10);
    if (!end || *end || uid == 0) return nullptr;
    return std::make_unique<HarogicSource>((uint64_t)uid);
}

bool harogicApiInstalled() { return htraApi().ok; }

} // namespace native
} // namespace dect2
