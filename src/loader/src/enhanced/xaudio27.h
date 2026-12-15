#pragma once
// The XAudio2 2.7 ABI (DirectX SDK June 2010, XAudio2_7.dll, created with CoCreateInstance): the game's sound
// system (sSound::NativeSystemXAudio2) uses it. The Windows SDK only has the 2.8+ headers, whose IXAudio2 and voice
// vtables differ, so this declares the 2.7 layout the loader calls through. All structures are byte packed, as in the
// SDK's xaudio2.h. Only what audio.cpp uses is here.

#include <windows.h>

#include <mmreg.h>

#include <cstddef>
#include <cstdint>

namespace enhanced::xa27
{
    // CLSID_XAudio2 / CLSID_XAudio2_Debug (2.7) and IID_IXAudio2 (2.7).
    inline constexpr GUID kClsidXAudio2 = {0x5a508685, 0xa254, 0x4fba, {0x9b, 0x82, 0x9a, 0x24, 0xb0, 0x03, 0x06, 0xaf}};
    inline constexpr GUID kClsidXAudio2Debug = {0xdb05ea35, 0x0329, 0x4d4b, {0xa5, 0x3a, 0x6d, 0xea, 0xd0, 0x3d, 0x38, 0x52}};
    inline constexpr GUID kIidIXAudio2 = {0x8bcf1f58, 0x9fe7, 0x4583, {0x8a, 0xc6, 0xe2, 0xad, 0xc4, 0x65, 0xc8, 0xbb}};

#pragma pack(push, 1)
    struct DeviceDetails
    {
        wchar_t deviceId[256];   // the MMDevice endpoint id
        wchar_t displayName[256];
        uint32_t role;           // XAUDIO2_DEVICE_ROLE: 1 console, 2 multimedia, 4 communications, 8 game, 0xF global default
        WAVEFORMATEXTENSIBLE outputFormat;
    };

    struct VoiceDetails
    {
        uint32_t creationFlags;
        uint32_t inputChannels;
        uint32_t inputSampleRate;
    };

    struct SendDescriptor
    {
        uint32_t flags;
        void* outputVoice; // IXAudio2Voice*
    };

    struct VoiceSends
    {
        uint32_t sendCount;
        SendDescriptor* sends;
    };

    struct EffectChain
    {
        uint32_t effectCount;
        void* effects; // XAUDIO2_EFFECT_DESCRIPTOR*
    };

    struct PerformanceData
    {
        uint64_t audioCyclesSinceLastQuery;
        uint64_t totalCyclesSinceLastQuery;
        uint32_t minimumCyclesPerQuantum;
        uint32_t maximumCyclesPerQuantum;
        uint32_t memoryUsageInBytes;
        uint32_t currentLatencyInSamples;
        uint32_t glitchesSinceEngineStarted;
        uint32_t activeSourceVoiceCount;
        uint32_t totalSourceVoiceCount;
        uint32_t activeSubmixVoiceCount;
        uint32_t activeResamplerCount;
        uint32_t activeMatrixMixCount;
        uint32_t activeXmaSourceVoices;
        uint32_t activeXmaStreams;
    };
#pragma pack(pop)
    static_assert(offsetof(DeviceDetails, outputFormat) == 1028);
    static_assert(sizeof(DeviceDetails) == 1068);
    static_assert(sizeof(SendDescriptor) == 8 && sizeof(VoiceSends) == 8);

    // IXAudio2 (2.7) vtable slots.
    enum EngineSlot
    {
        kQueryInterface = 0,
        kAddRef = 1,
        kRelease = 2,
        kGetDeviceCount = 3,
        kGetDeviceDetails = 4,
        kInitialize = 5,
        kRegisterForCallbacks = 6,
        kUnregisterForCallbacks = 7,
        kCreateSourceVoice = 8,
        kCreateSubmixVoice = 9,
        kCreateMasteringVoice = 10,
        kStartEngine = 11,
        kStopEngine = 12,
        kCommitChanges = 13,
        kGetPerformanceData = 14,
        kSetDebugConfiguration = 15,
    };

    // IXAudio2Voice (2.7) vtable slots, shared by source, submix and mastering voices.
    enum VoiceSlot
    {
        kGetVoiceDetails = 0,
        kSetOutputVoices = 1,
        kDestroyVoice = 18,
    };

    using GetDeviceCountFn = HRESULT(__stdcall*)(void* engine, uint32_t* count);
    using GetDeviceDetailsFn = HRESULT(__stdcall*)(void* engine, uint32_t index, DeviceDetails* details);
    using RegisterForCallbacksFn = HRESULT(__stdcall*)(void* engine, void* callback);
    using CreateSourceVoiceFn = HRESULT(__stdcall*)(void* engine, void** voice, const WAVEFORMATEX* format, uint32_t flags,
                                                    float maxFrequencyRatio, void* callback, const VoiceSends* sends,
                                                    const EffectChain* effects);
    using CreateSubmixVoiceFn = HRESULT(__stdcall*)(void* engine, void** voice, uint32_t channels, uint32_t sampleRate,
                                                    uint32_t flags, uint32_t stage, const VoiceSends* sends,
                                                    const EffectChain* effects);
    using CreateMasteringVoiceFn = HRESULT(__stdcall*)(void* engine, void** voice, uint32_t channels, uint32_t sampleRate,
                                                       uint32_t flags, uint32_t deviceIndex, const EffectChain* effects);
    using StartEngineFn = HRESULT(__stdcall*)(void* engine);
    using GetPerformanceDataFn = void(__stdcall*)(void* engine, PerformanceData* data);
    using GetVoiceDetailsFn = void(__stdcall*)(void* voice, VoiceDetails* details);
    using SetOutputVoicesFn = HRESULT(__stdcall*)(void* voice, const VoiceSends* sends);
    using DestroyVoiceFn = void(__stdcall*)(void* voice);

    // A COM-style object's vtable slot.
    template <typename Fn>
    Fn Slot(void* object, int slot)
    {
        return reinterpret_cast<Fn>((*reinterpret_cast<void***>(object))[slot]);
    }
}
