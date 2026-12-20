// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Harogic driver (source_harogic.cpp) against the fake HTRA API (harogic_fake.cpp): the list, the rate as an integer decimation of the
// converter, the reference level and the sample scale, the order of I and Q, a retune, a new rate, an overload, a stop that closes the
// analyser, a start while the bus is busy, and two analysers on the bus. Never touches a real device.
#include "../../core/src/source/native_common.h"
#include <filesystem>
#include <iostream>
using namespace dect2;

namespace dect2 { namespace native {
void listHarogic(std::vector<DeviceInfo>& out);
std::unique_ptr<IqSource> makeHarogic(const DeviceInfo& d);
bool harogicApiInstalled();
} }

static int failures = 0;
static constexpr double kPi = 3.14159265358979323846;
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << ": " #c << '\n'; ++failures; } } while (0)

static double (*num)(const char*) = nullptr;
static void (*setv)(const char*, double) = nullptr;

static bool approx(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// waits for fresh samples (the ring emptied first, then 150 ms), returns the mean magnitude and the mean phase step of the last 4096
static bool tone(IqRing& ring, double& mag, double& step) {
    std::vector<cf32> b(1 << 20);
    while (ring.read(b.data(), b.size())) {}
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    size_t got = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (got < 8192 && std::chrono::steady_clock::now() < end) {
        got += ring.read(b.data() + got, b.size() - got);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (got < 8192) return false;
    const cf32* x = b.data() + got - 4096;
    double m = 0;
    std::complex<double> s = 0;
    for (int k = 0; k < 4096; k++) {
        m += std::abs(x[k]);
        if (k) s += std::complex<double>(x[k]) * std::conj(std::complex<double>(x[k - 1]));
    }
    mag = m / 4096;
    step = std::arg(s);
    return true;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("onair-haragic-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
#ifdef _WIN32
    const auto file = dir / "htraapi.dll";
    _putenv_s("DECT2_NATIVE_LIBDIR", dir.string().c_str());
#elif defined(__APPLE__)
    const auto file = dir / "libhtraapi.dylib";
    setenv("DECT2_NATIVE_LIBDIR", dir.string().c_str(), 1);
#else
    const auto file = dir / "libhtraapi.so";
    setenv("DECT2_NATIVE_LIBDIR", dir.string().c_str(), 1);
#endif
    fs::copy_file(argv[1], file);
    native::DynLib fake;
    if (!fake.open({file.string()}) || !fake.get(num, "fake_htra_num") || !fake.get(setv, "fake_htra_set")) return 2;

    CHECK(native::harogicApiInstalled());

    // ---- the list: one SAE-90, its rate range, the gain that is the reference level, nothing opened for it
    std::vector<DeviceInfo> devs;
    native::listHarogic(devs);
    CHECK(devs.size() == 1);
    if (devs.size() != 1) { std::cerr << "no device\n"; return 1; }
    const DeviceInfo dev = devs[0];
    CHECK(dev.board == "harogic" && dev.serial == "3760876262930055240" && dev.nativeArgs == dev.serial);
    CHECK(dev.name.find("Harogic SAE-90 (E90 R2)") != std::string::npos);
    CHECK(dev.kind == DeviceInfo::Native && dev.isRadio() && !dev.canTransmit);
    CHECK(approx(dev.maxRateHz, 122.88e6, 1) && approx(dev.minRateHz, 122.88e6 / 65536, 1));
    CHECK(dev.gainMinDb == 0 && dev.gainMaxDb == 100 && !dev.gainNote.empty());
    CHECK(dev.settings.size() >= 5);
    CHECK(num("query") >= 1 && num("open") == 0);

    DeviceInfo bad = dev;
    bad.nativeArgs = "nonsense";
    CHECK(!native::makeHarogic(bad));

    // ---- a start: 16 Msps asked, the analyser runs at 122.88/7 = 17.55 Msps (the smallest rate at or above the ask)
    auto src = native::makeHarogic(dev);
    CHECK((bool)src);
    IqRing ring(1 << 22);
    TuneSettings s;
    s.centerHz = 1e9;
    s.sampleRate = 16e6;
    s.gainDb = 30;
    std::string err;
    CHECK(src->start(s, ring, err));
    if (!err.empty()) std::cerr << "note: " << err << '\n';
    CHECK(approx(src->sampleRate(), 122.88e6 / 7.0, 1));
    CHECK(num("decimation") == 7);
    CHECK(num("trigger") == 2 /* Bus */ && num("mode") == 1 /* Adaptive */);
    CHECK(num("bus_start") >= 1 && num("bus_stop") == 0);
    CHECK(num("format") == 0 /* Complex16bit */ && num("centre") == 1e9);
    CHECK(num("ref") == -30 && num("atten") == -1 && num("ifbw") == 0 && num("dcc") == 0);
    CHECK(src->realtimeHardware());

    // the tone is at +rate/8 and at half of the reference level; I leads Q (a negative step would be swapped or inverted)
    double mag = 0, step = 0;
    CHECK(tone(ring, mag, step));
    CHECK(approx(step, kPi / 4, 0.02));
    CHECK(approx(mag, 0.5, 0.02));

    // ---- a retune: the frequency and the gain (the reference level), the stream goes on
    s.centerHz = 500e6;
    s.gainDb = 50;
    CHECK(src->retune(s, err));
    CHECK(num("centre") == 5e8 && num("ref") == -50);
    CHECK(tone(ring, mag, step));
    CHECK(approx(mag, 5.0, 0.2));   // 20 dB lower reference level, the same volts: ten times the level
    CHECK(approx(step, kPi / 4, 0.02));

    // ---- a new rate: the stream stops, the analyser is configured again with another decimation, the stream restarts
    s.sampleRate = 10e6;
    CHECK(src->retune(s, err));
    CHECK(approx(src->sampleRate(), 122.88e6 / 12.0, 1));
    CHECK(num("decimation") == 12);
    CHECK(tone(ring, mag, step));

    // ---- an overloaded IF is reported on the status line
    setv("overflow", 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(!src->statusNote().empty());
    setv("overflow", 0);

    // ---- a stop ends the bus trigger and closes the analyser
    const double closes = num("close"), stops = num("bus_stop");
    src->stop();
    CHECK(num("close") == closes + 1 && num("bus_stop") == stops + 1);

    // ---- a start while the bus is taken fails with the library's reason (after the usual retries)
    auto busySrc = native::makeHarogic(dev);
    setv("busy", 1);
    const auto t0 = std::chrono::steady_clock::now();
    err.clear();
    CHECK(!busySrc->start(s, ring, err));
    CHECK(!err.empty() && err.find("Harogic") != std::string::npos);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(6));
    setv("busy", 0);

    // ---- a start after a stop opens the analyser again
    err.clear();
    CHECK(busySrc->start(s, ring, err));
    CHECK(tone(ring, mag, step));
    busySrc->stop();

    // ---- two analysers on the bus
    setv("count", 2);
    devs.clear();
    native::listHarogic(devs);
    CHECK(devs.size() == 2);
    if (devs.size() == 2) CHECK(devs[0].serial != devs[1].serial && devs[1].name.find("E90 R3") != std::string::npos);

    fs::remove_all(dir);
    if (failures) std::cerr << failures << " check(s) failed\n";
    return failures ? 1 : 0;
}
