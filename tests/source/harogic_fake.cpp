// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// A fake Harogic HTRA API (libhtraapi) for tests/source/test_harogic.cpp: the functions source_harogic.cpp loads, with the same names and
// the declarations of core/src/source/htra_api_min.h. It lists one or two SAE-90 (E90) analysers, keeps what was configured, and plays a
// tone in int16 IQ packets (an eighth of a turn per sample: +rate/8). The samples are int16 counts times IQS_ScaleToV volts, with
// ScaleToV fixed, so the reference level (the gain slider) changes the level OnAir sees, as on a real analyser.
// fake_htra_num / fake_htra_set let the test look at the state and steer it.
#include "../../core/src/source/htra_api_min.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#define FAKE_EXPORT extern "C" __declspec(dllexport)
#else
#define FAKE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

using namespace dect2::harogic;

namespace {

constexpr double kNativeRate = 122.88e6;
constexpr uint32_t kPacketSamples = 4096;
constexpr float kScaleToV = 0.0070710678118654755f / 32768.0f;   // half of a -30 dBm signal's amplitude per count
constexpr int16_t kAmplitude = 16384;          // half of full scale
constexpr double kPi = 3.14159265358979323846;

std::recursive_mutex mu;
std::map<std::string, double> num;

double get(const std::string& k, double def = 0) { auto it = num.find(k); return it == num.end() ? def : it->second; }
void bump(const std::string& k) { num[k] = get(k) + 1; }

bool open = false, configured = false, triggered = false;
uint64_t openUid = 0;
double centre = 1e9, ref = 0;
uint32_t decimation = 1;
DataFormat_TypeDef format = Complex16bit;
IQS_TriggerSource_TypeDef triggerSource = FreeRun;
TriggerMode_TypeDef triggerMode = Adaptive;
uint32_t busTimeout = 2000;
uint16_t analogIfbw = 0, gainGrade = 0;
PreamplifierState_TypeDef preamp = AutoOn;
DCCancelerMode_TypeDef dcc = DCCOff;
QDCMode_TypeDef qdc = QDCOff;
int8_t atten = -1;
double nativeRate = kNativeRate;
std::vector<int16_t> packet(kPacketSamples * 2);
double phase = 0;
uint64_t packets = 0;

uint64_t uidOf(int i) { return 3760876262930055240ull + (uint64_t)i; }

void reset() {
    open = configured = false;
    triggered = false;
    openUid = 0;
    centre = 1e9; ref = 0; decimation = 1;
    format = Complex16bit; triggerSource = FreeRun; triggerMode = Adaptive; busTimeout = 2000;
    analogIfbw = gainGrade = 0; preamp = AutoOn; dcc = DCCOff; qdc = QDCOff; atten = -1;
    nativeRate = kNativeRate;
    phase = 0;
}

} // namespace

FAKE_EXPORT double fake_htra_num(const char* k) { std::lock_guard<std::recursive_mutex> l(mu); return get(k); }
FAKE_EXPORT void fake_htra_set(const char* k, double v) { std::lock_guard<std::recursive_mutex> l(mu); num[k] = v; }
FAKE_EXPORT void fake_htra_reset() { std::lock_guard<std::recursive_mutex> l(mu); reset(); num.clear(); }

FAKE_EXPORT int Get_APIVersion(void) { return (0 << 16) | (55 << 8) | 58; }

FAKE_EXPORT int Device_QueryDeviceInfoWithBus(int DeviceNum, const BootProfile_TypeDef* boot, BootInfo_TypeDef* info) {
    std::lock_guard<std::recursive_mutex> l(mu);
    bump("query");
    if (!boot || boot->PhysicalInterface != USB) return -98;
    if (DeviceNum < 0 || DeviceNum >= (int)get("count", 1)) return 10068;
    if (get("busy") > 0) return -8;
    memset(info, 0, sizeof *info);
    info->DeviceInfo.DeviceUID = uidOf(DeviceNum);
    info->DeviceInfo.Model = (uint16_t)(12 + DeviceNum);
    info->DeviceInfo.HardwareVersion = 3;
    info->DeviceInfo.MFWVersion = 0x00370067;
    info->DeviceInfo.FFWVersion = 0x00370067;
    info->APIVersion = Get_APIVersion();
    info->BusVersion = 0x00080037;
    return 0;
}

FAKE_EXPORT int Device_Open(void** Device, int DeviceNum, const BootProfile_TypeDef* boot, BootInfo_TypeDef* info) {
    std::lock_guard<std::recursive_mutex> l(mu);
    bump("open");
    if (!Device || !boot) return -98;
    if (open) return -8;   // the bus is taken
    if (get("busy") > 0) return -8;
    if (DeviceNum < 0 || DeviceNum >= (int)get("count", 1)) return 10068;
    Device_QueryDeviceInfoWithBus(DeviceNum, boot, info);
    memset(info, 0, sizeof *info);
    info->DeviceInfo.DeviceUID = uidOf(DeviceNum);
    info->DeviceInfo.Model = (uint16_t)(12 + DeviceNum);
    info->DeviceInfo.HardwareVersion = 3;
    info->DeviceInfo.MFWVersion = 0x00370067;
    info->DeviceInfo.FFWVersion = 0x00370067;
    info->APIVersion = Get_APIVersion();
    info->BusVersion = 0x00080037;
    if (get("open_warning") > 0) { info->Warnings = 1; info->WarningCodes[0] = kWarningClockUnlockedSys; }
    open = true;
    openUid = uidOf(DeviceNum);
    configured = false;
    *Device = reinterpret_cast<void*>(0x68747261);
    return 0;
}

FAKE_EXPORT int Device_Close(void** Device) {
    std::lock_guard<std::recursive_mutex> l(mu);
    bump("close");
    if (!Device || !*Device) return 0;
    if (!open) return -99;
    open = false;
    configured = false;
    *Device = nullptr;
    return 0;
}

FAKE_EXPORT void IQS_ProfileDeInit(void** Device, IQS_Profile_TypeDef* p) {
    std::lock_guard<std::recursive_mutex> l(mu);
    if (!p) return;
    memset(p, 0, sizeof *p);
    p->CenterFreq_Hz = 1e9;
    p->RefLevel_dBm = 0;
    p->DecimateFactor = 1;
    p->RxPort = ExternalPort;
    p->BusTimeout_ms = 2000;
    p->TriggerSource = FreeRun;
    p->TriggerMode = Adaptive;
    p->DataFormat = Complex16bit;
    p->Preamplifier = AutoOn;
    p->ReferenceClockSource = ReferenceClockSource_Internal;
    p->ReferenceClockFrequency = 10e6;
    p->NativeIQSampleRate_SPS = nativeRate;
    p->Atten = -1;
    p->QDCIGain = 1; p->QDCQGain = 1;
    bump("deinit");
}

FAKE_EXPORT int IQS_Configuration(void** Device, const IQS_Profile_TypeDef* in, IQS_Profile_TypeDef* out, IQS_StreamInfo_TypeDef* si) {
    std::lock_guard<std::recursive_mutex> l(mu);
    bump("configure");
    if (!open || !Device || !*Device) return -8;
    if (!in || !out || !si) return -98;
    if (in->DecimateFactor < 1 || in->DecimateFactor > 65536) return kErrorDecimateOutOfRange;
    if (in->DataFormat != Complex16bit) return kErrorIqsDataFormat;
    if (in->CenterFreq_Hz < 0 || in->CenterFreq_Hz > 40e9) return kErrorParamOutOfRange;
    if (in->RefLevel_dBm < -120 || in->RefLevel_dBm > 30) return kErrorParamOutOfRange;
    centre = in->CenterFreq_Hz;
    ref = in->RefLevel_dBm;
    decimation = in->DecimateFactor;
    format = in->DataFormat;
    triggerSource = in->TriggerSource;
    triggerMode = in->TriggerMode;
    busTimeout = in->BusTimeout_ms;
    analogIfbw = in->AnalogIFBWGrade;
    preamp = in->Preamplifier;
    dcc = in->DCCancelerMode;
    qdc = in->QDCMode;
    atten = in->Atten;
    nativeRate = in->NativeIQSampleRate_SPS;
    configured = true;
    triggered = false;   // IQS_Configuration stops the acquisition; a bus trigger starts it again
    num["centre"] = centre;
    num["ref"] = ref;
    num["decimation"] = decimation;
    num["format"] = format;
    num["trigger"] = triggerSource;
    num["mode"] = triggerMode;
    num["bus_timeout"] = busTimeout;
    num["ifbw"] = analogIfbw;
    num["preamp"] = preamp;
    num["dcc"] = dcc;
    num["qdc"] = qdc;
    num["atten"] = atten;
    num["native_rate"] = nativeRate;
    *out = *in;
    memset(si, 0, sizeof *si);
    si->Bandwidth = nativeRate / decimation;
    si->IQSampleRate = nativeRate / decimation;
    si->PacketSamples = kPacketSamples;
    si->PacketDataSize = kPacketSamples * 4;
    si->GainParameter = 0;
    return 0;
}

FAKE_EXPORT int IQS_GetIQStream_PM1(void** Device, IQStream_TypeDef* st) {
    std::lock_guard<std::recursive_mutex> l(mu);
    if (!open || !Device || !*Device || !st) return -8;
    if (!configured) return -99;
    if (!triggered) return kWarningBusTimeout;   // the vendor's free-run delivers nothing; a bus trigger starts the stream
    if (get("timeout") > 0) return kWarningBusTimeout;
    if (get("stream_error") > 0) return -99;
    // a tone at +rate/8: phase advances by pi/4 per sample; I leads Q when the phase grows
    const double dphase = 0.25 * kPi;
    for (uint32_t i = 0; i < kPacketSamples; i++) {
        packet[2 * i] = (int16_t)std::lround(kAmplitude * std::cos(phase));
        packet[2 * i + 1] = (int16_t)std::lround(kAmplitude * std::sin(phase));
        phase += dphase;
        if (phase > 2 * kPi) phase -= 2 * kPi;
    }
    memset(st, 0, sizeof *st);
    st->AlternIQStream = packet.data();
    st->IQS_ScaleToV = kScaleToV;
    st->IQS_StreamInfo.Bandwidth = nativeRate / decimation;
    st->IQS_StreamInfo.IQSampleRate = nativeRate / decimation;
    st->IQS_StreamInfo.PacketSamples = kPacketSamples;
    st->IQS_StreamInfo.PacketDataSize = kPacketSamples * 4;
    st->IQS_Profile.CenterFreq_Hz = centre;
    st->IQS_Profile.RefLevel_dBm = ref;
    st->IQS_Profile.DecimateFactor = decimation;
    st->IQS_Profile.NativeIQSampleRate_SPS = nativeRate;
    st->DeviceInfo.DeviceUID = openUid;
    st->DeviceInfo.Model = 12;
    st->DeviceState.SampleRate = (uint32_t)(nativeRate / decimation);
    st->DeviceState.DecimateFactor = (uint16_t)decimation;
    st->DeviceState.IFOverflow = (uint16_t)(get("overflow") > 0 ? 1 : 0);
    st->MaxPower_dBm = -20;
    packets++;
    num["packets"] = (double)packets;
    return 0;
}

FAKE_EXPORT int IQS_BusTriggerStart(void** Device) { std::lock_guard<std::recursive_mutex> l(mu); (void)Device; bump("bus_start"); if (!open || !configured) return -8; triggered = true; return 0; }
FAKE_EXPORT int IQS_BusTriggerStop(void** Device) { std::lock_guard<std::recursive_mutex> l(mu); (void)Device; bump("bus_stop"); triggered = false; return open ? 0 : -8; }
