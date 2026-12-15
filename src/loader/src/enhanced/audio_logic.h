#pragma once
// The decisions of the audio device follow (audio.cpp): which XAudio2 device is Windows' default output, and when the
// game's output has to move. No Windows calls, so test/audio_logic_test.cpp runs them on any platform.

#include <cstdint>
#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

namespace enhanced::audio
{
    // An XAudio2 2.7 device (GetDeviceDetails): its MMDevice endpoint id and its role bits.
    struct Device
    {
        std::wstring id;
        uint32_t role = 0;
    };

    // XAUDIO2_DEVICE_ROLE's console and global default bits.
    inline constexpr uint32_t kRoleDefaultConsole = 0x1;

    // Endpoint ids are compared without case ("{0.0.0.00000000}.{GUID}"; the GUID's case differs between APIs).
    inline bool SameId(std::wstring_view a, std::wstring_view b)
    {
        if (a.size() != b.size() || a.empty())
            return false;
        for (size_t i = 0; i < a.size(); i++)
            if (std::towlower(a[i]) != std::towlower(b[i]))
                return false;
        return true;
    }

    // The XAudio2 device index to bind: the one whose id is Windows' default render endpoint (eRender, eConsole);
    // without a match (no default endpoint, or XAudio2 doesn't list it), the device XAudio2 marks as the console
    // default, else device 0, as the game itself does. -1 when there is no device at all.
    inline int PickDevice(const std::vector<Device>& devices, std::wstring_view defaultId)
    {
        if (devices.empty())
            return -1;
        for (size_t i = 0; i < devices.size(); i++)
            if (SameId(devices[i].id, defaultId))
                return static_cast<int>(i);
        for (size_t i = 0; i < devices.size(); i++)
            if ((devices[i].role & kRoleDefaultConsole) != 0)
                return static_cast<int>(i);
        return 0;
    }

    enum class Reason
    {
        None,           // nothing to do
        DefaultChanged, // Windows' default output is another device than the one the game plays on
        DeviceLost,     // the device the game plays on was removed or disabled
        CriticalError,  // XAudio2 stopped (OnCriticalError): the output is rebuilt even on the same device
        Forced,         // a test asked for it (bot AudioTest 1)
    };

    struct State
    {
        bool enabled = true;    // Options > Enhanced > Follow default audio device
        bool haveGraph = false; // the game's engine and our output voices exist
        std::wstring boundId;   // the endpoint the real mastering voice plays on
        bool boundLost = false; // that endpoint was removed or disabled since
        bool criticalError = false;
        bool forced = false;
    };

    // Whether (and why) the real mastering voice has to be made again, given Windows' default render endpoint now.
    // A critical error and a forced test always rebuild (the engine needs it); the setting only gates following
    // Windows' default and a lost device. With the setting off the game keeps the device it has, as without the loader.
    inline Reason Decide(const State& s, std::wstring_view defaultId)
    {
        if (!s.haveGraph)
            return Reason::None;
        if (s.forced)
            return Reason::Forced;
        if (s.criticalError)
            return Reason::CriticalError;
        if (!s.enabled)
            return Reason::None;
        if (s.boundLost)
            return Reason::DeviceLost;
        if (!defaultId.empty() && !SameId(s.boundId, defaultId))
            return Reason::DefaultChanged;
        return Reason::None;
    }

    inline const char* ReasonName(Reason r)
    {
        switch (r)
        {
        case Reason::None: return "none";
        case Reason::DefaultChanged: return "default device changed";
        case Reason::DeviceLost: return "device removed";
        case Reason::CriticalError: return "XAudio2 critical error";
        case Reason::Forced: return "test";
        }
        return "?";
    }

    // The processing stage of our "mastering" submix voice: above every submix the game makes (it uses 1 and 2), so
    // all of them may send to it.
    inline constexpr uint32_t kProxyStage = 0x7FFFFFFF;
}
