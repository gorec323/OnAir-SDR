// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The few functions, structures and constants of Harogic's HTRA API (libhtraapi.so / htraapi.dll, the library of SAStudio 4, for the
// real-time spectrum analysers of the SAE, SAM, NX and TRX families) that source_harogic.cpp uses, declared here from the vendor's
// htra_api.h (API 0.55) so that nothing of Harogic's is needed to build OnAir. The structures are copied field for field: the library
// writes into them, so the order and the types are what the vendor's header says. The library itself is the user's to install; it is
// loaded at run time. docs/HAROGIC.md
#pragma once
#include <cstdint>

namespace dect2 {
namespace harogic {

typedef int Status;   // APIRETVAL_*: 0 is "no error", below 0 an error or a warning
constexpr Status kNoError = 0;
constexpr Status kWarningBusTimeout = -10;           // the device did not answer in time (or no trigger came)
constexpr Status kWarningIfOverflow = -12;           // the IF is saturated: lower the reference level
constexpr Status kWarningReconfigure = -14;          // the temperature moved: configure again for the best performance
constexpr Status kWarningClockUnlockedSys = -15;
constexpr Status kWarningClockUnlockedAdc = -16;
constexpr Status kWarningClockUnlockedIfLo = -17;
constexpr Status kWarningClockUnlockedRfLo = -18;
constexpr Status kErrorAdcState = -19;
constexpr Status kErrorParamOutOfRange = -98;
constexpr Status kErrorFunctionInternal = -99;
constexpr Status kErrorDecimateOutOfRange = -201;
constexpr Status kErrorIqsDataFormat = -202;
constexpr Status kErrorNoDevice = 10068;

// ------------------------------------------------------------------ enumerations (values as htra_api.h, API 0.55)

enum PhysicalInterface_TypeDef { USB = 0x00, QSFP = 0x02, ETH = 0x03, HLVDS = 0x04, VIRTUAL = 0x07 };
enum DevicePowerSupply_TypeDef { USBPortAndPowerPort = 0x00, USBPortOnly = 0x01, Others = 0x02 };
enum IPVersion_TypeDef { IPv4 = 0x00, IPv6 = 0x01 };
enum SysPowerState_TypeDef { PowerON = 0x00, RFPowerOFF = 0x01, RFStandby = 0x02 };
enum RxPort_TypeDef { ExternalPort = 0x00, InternalPort = 0x01, ANT_Port = 0x02, TR_Port = 0x03, SWR_Port = 0x04, INT_Port = 0x05 };
enum GainStrategy_TypeDef { LowNoisePreferred = 0x00, HighLinearityPreferred = 0x01 };
enum TriggerEdge_TypeDef { RisingEdge = 0x00, FallingEdge = 0x01, DoubleEdge = 0x02 };
enum TriggerOutMode_TypeDef { TriggerOutNone = 0x00, PerHop = 0x01, PerSweep = 0x02, PerProfile = 0x03 };
enum TriggerOutPulsePolarity_TypeDef { Positive = 0x00, Negative = 0x01 };
enum PreamplifierState_TypeDef { AutoOn = 0x00, ForcedOff = 0x01 };
enum ReferenceClockSource_TypeDef { ReferenceClockSource_Internal = 0x00, ReferenceClockSource_External = 0x01, ReferenceClockSource_Internal_Premium = 0x02, ReferenceClockSource_External_Forced = 0x03 };
enum SystemClockSource_TypeDef { SystemClockSource_Internal = 0x00, SystemClockSource_External = 0x01 };
enum IQS_TriggerSource_TypeDef { FreeRun = 0x00, External = 0x01, Bus = 0x02, Level = 0x03, Timer = 0x04, TxSweep = 0x05, MultiDevSyncByExt = 0x06, MultiDevSyncByGNSS1PPS = 0x07, SpectrumMask = 0x08, GNSS1PPS = 0x09 };
enum TriggerTimerSync_TypeDef { NoneSync = 0x00, SyncToExt_RisingEdge = 0x01, SyncToExt_FallingEdge = 0x02, SyncToExt_SingleRisingEdge = 0x03, SyncToExt_SingleFallingEdge = 0x04, SyncToGNSS1PPS_RisingEdge = 0x05, SyncToGNSS1PPS_FallingEdge = 0x06, SyncToGNSS1PPS_SingleRisingEdge = 0x07, SyncToGNSS1PPS_SingleFallingEdge = 0x08 };
enum DCCancelerMode_TypeDef { DCCOff = 0x00, DCCHighPassFilterMode = 0x01, DCCManualOffsetMode = 0x02, DCCAutoOffsetMode = 0x03 };
enum QDCMode_TypeDef { QDCOff = 0x00, QDCManualMode = 0x01, QDCAutoMode = 0x02 };
enum TriggerMode_TypeDef { FixedPoints = 0x00, Adaptive = 0x01 };
enum DataFormat_TypeDef { Complex16bit = 0x00, Complex32bit = 0x01, Complex8bit = 0x02 };
enum LOOptimization_TypeDef { LOOpt_Auto = 0x00, LOOpt_Speed = 0x01, LOOpt_Spur = 0x02, LOOpt_PhaseNoise = 0x03 };

// ------------------------------------------------------------------ structures (field for field, htra_api.h, API 0.55)

// Startup configuration. Zero it and set PhysicalInterface (USB for the SAE / SAM).
struct BootProfile_TypeDef {
    PhysicalInterface_TypeDef PhysicalInterface;
    DevicePowerSupply_TypeDef DevicePowerSupply;
    IPVersion_TypeDef ETH_IPVersion;
    uint8_t ETH_IPAddress[16];
    uint16_t ETH_RemotePort;
    int32_t ETH_ErrorCode;
    int32_t ETH_ReadTimeOut;
};

// Device model: Model is the code of the model (E90 R0 is 10 ... see modelName() in source_harogic.cpp)
struct DeviceInfo_TypeDef {
    uint64_t DeviceUID;
    uint16_t Model;
    uint16_t HardwareVersion;
    uint32_t MFWVersion;
    uint32_t FFWVersion;
};

// What Device_Open reports about the start-up
struct BootInfo_TypeDef {
    DeviceInfo_TypeDef DeviceInfo;
    uint32_t BusSpeed;
    uint32_t BusVersion;
    uint32_t APIVersion;
    int ErrorCodes[7];
    int Errors;
    int WarningCodes[7];
    int Warnings;
};

// Per-packet device state
struct DeviceState_TypeDef {
    int16_t Temperature;        // Celsius = 0.01 * Temperature
    uint16_t RFState;
    uint16_t BBState;
    double AbsoluteTimeStamp;
    float Latitude;
    float Longitude;
    uint16_t GainPattern;
    int64_t RFCFreq;
    uint32_t ConvertPattern;
    uint32_t NCOFTW;
    uint32_t SampleRate;        // ADC rate / decimation, as the packet was taken
    uint16_t CPU_BCFlag;
    uint16_t IFOverflow;        // the converter or the IF was overdriven
    uint16_t DecimateFactor;
    uint16_t OptionState;
};

// The IQ stream configuration (IQS_ProfileDeInit fills it with the device's defaults)
struct IQS_Profile_TypeDef {
    double CenterFreq_Hz;
    double RefLevel_dBm;
    uint32_t DecimateFactor;
    RxPort_TypeDef RxPort;
    uint32_t BusTimeout_ms;
    IQS_TriggerSource_TypeDef TriggerSource;
    TriggerEdge_TypeDef TriggerEdge;
    TriggerMode_TypeDef TriggerMode;
    uint64_t TriggerLength;
    TriggerOutMode_TypeDef TriggerOutMode;
    TriggerOutPulsePolarity_TypeDef TriggerOutPulsePolarity;
    double TriggerLevel_dBm;
    double TriggerLevel_SafeTime;
    double TriggerDelay;
    double PreTriggerTime;
    TriggerTimerSync_TypeDef TriggerTimerSync;
    double TriggerTimer_Period;
    uint8_t EnableReTrigger;
    double ReTrigger_Period;
    uint16_t ReTrigger_Count;
    DataFormat_TypeDef DataFormat;
    GainStrategy_TypeDef GainStrategy;
    PreamplifierState_TypeDef Preamplifier;
    uint8_t AnalogIFBWGrade;
    uint8_t IFGainGrade;
    uint8_t EnableDebugMode;
    ReferenceClockSource_TypeDef ReferenceClockSource;
    double ReferenceClockFrequency;
    uint8_t EnableReferenceClockOut;
    SystemClockSource_TypeDef SystemClockSource;
    double ExternalSystemClockFrequency;
    double NativeIQSampleRate_SPS;
    uint8_t EnableIFAGC;
    int8_t Atten;
    DCCancelerMode_TypeDef DCCancelerMode;
    QDCMode_TypeDef QDCMode;
    float QDCIGain;
    float QDCQGain;
    float QDCPhaseComp;
    int8_t DCCIOffset;
    int8_t DCCQOffset;
    LOOptimization_TypeDef LOOptimization;
};

// What IQS_Configuration reports about the stream it set up
struct IQS_StreamInfo_TypeDef {
    double Bandwidth;           // the receiver's physical or digital bandwidth
    double IQSampleRate;        // samples per second per channel
    uint64_t PacketCount;
    uint64_t StreamSamples;
    uint64_t StreamDataSize;
    uint32_t PacketSamples;     // samples in one IQS_GetIQStream packet
    uint32_t PacketDataSize;    // valid bytes in one packet
    uint32_t GainParameter;
};

struct IQS_TriggerInfo_TypeDef {
    uint64_t SysTimerCountOfFirstDataPoint;
    uint16_t InPacketTriggeredDataSize;
    uint16_t InPacketTriggerEdges;
    uint32_t StartDataIndexOfTriggerEdges[25];
    uint64_t SysTimerCountOfEdges[25];
    int8_t EdgeType[25];
};

// The packet IQS_GetIQStream_PM1 hands out: AlternIQStream points into the library, PacketDataSize bytes of interleaved I and Q
struct IQStream_TypeDef {
    void* AlternIQStream;
    float IQS_ScaleToV;         // an integer sample times this is volts
    float MaxPower_dBm;
    uint32_t MaxIndex;
    IQS_Profile_TypeDef IQS_Profile;
    IQS_StreamInfo_TypeDef IQS_StreamInfo;
    IQS_TriggerInfo_TypeDef IQS_TriggerInfo;
    DeviceInfo_TypeDef DeviceInfo;
    DeviceState_TypeDef DeviceState;
};

// ------------------------------------------------------------------ the functions source_harogic.cpp loads

extern "C" {
typedef int (*GetApiVersionFn)(void);
typedef int (*DeviceOpenFn)(void** Device, int DeviceNum, const BootProfile_TypeDef* BootProfile, BootInfo_TypeDef* BootInfo);
typedef int (*DeviceCloseFn)(void** Device);
typedef int (*DeviceQueryWithBusFn)(int DeviceNum, const BootProfile_TypeDef* BootProfile, BootInfo_TypeDef* BootInfo);
typedef int (*DeviceQueryInfoFn)(void** Device, DeviceInfo_TypeDef* DeviceInfo);
typedef int (*DeviceQueryStateFn)(void** Device, DeviceState_TypeDef* DeviceState);
typedef int (*DeviceSetPowerFn)(void** Device, SysPowerState_TypeDef SysPowerState);
typedef void (*IqsProfileDeInitFn)(void** Device, IQS_Profile_TypeDef* Profile);
typedef int (*IqsConfigurationFn)(void** Device, const IQS_Profile_TypeDef* ProfileIn, IQS_Profile_TypeDef* ProfileOut, IQS_StreamInfo_TypeDef* StreamInfo);
typedef int (*IqsGetStreamFn)(void** Device, IQStream_TypeDef* IQStream);
typedef int (*DeviceVoidFn)(void** Device);   // IQS_BusTriggerStart / IQS_BusTriggerStop
}

} // namespace harogic
} // namespace dect2
