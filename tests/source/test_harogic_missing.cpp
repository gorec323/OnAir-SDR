// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Harogic driver without Harogic's library: the analyser is not listed, and a start says in plain words what to install. The fake
// library is not there: DECT2_NATIVE_LIBDIR points at an empty folder.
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
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << ": " #c << '\n'; ++failures; } } while (0)

int main() {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("onair-haragic-missing-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
#ifdef _WIN32
    _putenv_s("DECT2_NATIVE_LIBDIR", dir.string().c_str());
#else
    setenv("DECT2_NATIVE_LIBDIR", dir.string().c_str(), 1);
#endif
    CHECK(!native::harogicApiInstalled());
    std::vector<DeviceInfo> devs;
    native::listHarogic(devs);
    CHECK(devs.empty());

    DeviceInfo d;
    d.kind = DeviceInfo::Native;
    d.board = "harogic";
    d.serial = "3760876262930055241";
    d.nativeArgs = d.serial;
    auto src = native::makeHarogic(d);
    CHECK((bool)src);
    if (src) {
        IqRing ring(1 << 16);
        TuneSettings s;
        s.centerHz = 100e6;
        s.sampleRate = 2e6;
        std::string err;
        CHECK(!src->start(s, ring, err));
        CHECK(err.find("HTRA API is not installed") != std::string::npos);
        CHECK(err.find("docs/HAROGIC.md") != std::string::npos);
    }
    fs::remove_all(dir);
    if (failures) std::cerr << failures << " check(s) failed\n";
    return failures ? 1 : 0;
}
