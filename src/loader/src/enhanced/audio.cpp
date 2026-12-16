// The game's sound follows Windows' default output device (always; there is no option). See the Audio wiki page.
//
// The game (sSound::NativeSystemXAudio2, Jan 28 2025 build) creates an XAudio2 2.7 engine with CoCreateInstance and
// one mastering voice on XAudio2 device 0, the default device at that moment, and never looks at the device again:
// after a change of Windows' default output it keeps playing on the old device, and goes silent when that device is
// removed (XAudio2 stops with a critical error). XAudio2 2.7 can't move a mastering voice, so the loader puts a
// submix voice of its own where the game expects its mastering voice:
//
//   the game's voices -> "mastering" submix voice (ours, with the game's effect chain) -> real mastering voice (ours)
//
// When the default device changes (IMMNotificationClient, eRender / eConsole), when the device is removed, or after
// an XAudio2 critical error, only the real mastering voice is made again on the new device and the submix voice is
// pointed at it. The game's voices, their buffers and its streams are not touched, so what plays keeps playing.
//
// The hooks: CoCreateInstance in the exe's import table; in the engine's vtable CreateSourceVoice,
// CreateSubmixVoice and CreateMasteringVoice; in the source and submix voices' vtables SetOutputVoices (a send list of
// NULL means "the mastering voice", which has to be ours) and DestroyVoice (the game's mastering voice is our
// submix). The vtables are XAudio2_7.dll's, and only this process uses them.

#include "audio_logic.h"
#include "hook.h"
#include "loader.h"
#include "log.h"
#include "xaudio27.h"

#include <mmdeviceapi.h>

#include <atomic>
#include <cstdio>
#include <cwchar>
#include <vector>

namespace
{
    using namespace enhanced::xa27;
    namespace logic = enhanced::audio;

    decltype(&CoCreateInstance) s_realCoCreateInstance;

    // Written out, so neither compiler needs uuid.lib or __uuidof declarations for them.
    constexpr GUID kClsidMMDeviceEnumerator = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
    constexpr GUID kIidIMMDeviceEnumerator = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
    constexpr GUID kIidIMMNotificationClient = {0x7991eec9, 0x7e89, 0x4d85, {0x83, 0x90, 0x6c, 0x70, 0x3c, 0xec, 0x60, 0xc0}};
    constexpr GUID kIidIUnknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

    // The originals of the slots we replace.
    CreateSourceVoiceFn s_createSourceVoice;
    CreateSubmixVoiceFn s_createSubmixVoice;
    CreateMasteringVoiceFn s_createMasteringVoice;
    using ReleaseFn = ULONG(__stdcall*)(void* object);
    ReleaseFn s_engineRelease;
    SetOutputVoicesFn s_sourceSetOutputVoices;
    SetOutputVoicesFn s_submixSetOutputVoices;
    DestroyVoiceFn s_submixDestroyVoice;
    void** s_engineVtable;
    void** s_sourceVtable;
    void** s_submixVtable;

    // The graph. s_proxy is set once the game's "mastering voice" exists and cleared when the game destroys it; the
    // rest only changes under s_lock (exclusive): a rebind, and the game destroying its mastering voice.
    SRWLOCK s_lock = SRWLOCK_INIT;
    std::atomic<void*> s_engine{nullptr};
    std::atomic<void*> s_proxy{nullptr};
    void* s_master;
    uint32_t s_channels;
    uint32_t s_sampleRate;
    int s_boundIndex = -1;
    wchar_t s_boundId[256];
    wchar_t s_boundName[256];

    // Set from callbacks (MMDevice and XAudio2 threads): never take s_lock there, only flag and wake the worker.
    std::atomic<bool> s_criticalError{false};
    std::atomic<bool> s_boundLost{false};
    std::atomic<bool> s_defaultChanged{false};
    std::atomic<int> s_forceIndex{-2}; // -2 none, -1 the default device, else an XAudio2 device index
    std::atomic<unsigned> s_rebinds{0};
    std::atomic<unsigned> s_failures{0};
    // Under s_lock: XAudio2 stopped with a critical error and hasn't been started again yet; failed rebinds in a row.
    bool s_needsStart;
    unsigned s_failStreak;
    HANDLE s_wake;

    template <typename T>
    bool PatchSlot(void** vtable, int slot, T hook, T& original)
    {
        void* current = vtable[slot];
        if (current == reinterpret_cast<void*>(hook))
            return true;
        // The original first: another thread may call through the slot as soon as it points at the hook.
        original = reinterpret_cast<T>(current);
        void* value = reinterpret_cast<void*>(hook);
        return enhanced::WriteMemory(&vtable[slot], &value, sizeof(value));
    }

    // --- Devices ----------------------------------------------------------------------------------------

    IMMDeviceEnumerator* NewEnumerator()
    {
        IMMDeviceEnumerator* e = nullptr;
        auto create = s_realCoCreateInstance != nullptr ? s_realCoCreateInstance : &CoCreateInstance;
        if (FAILED(create(kClsidMMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER, kIidIMMDeviceEnumerator,
                          reinterpret_cast<void**>(&e))))
            return nullptr;
        return e;
    }

    // Windows' default render endpoint for the console role, or "" if there is none.
    std::wstring DefaultEndpointId(IMMDeviceEnumerator* e)
    {
        std::wstring id;
        IMMDevice* device = nullptr;
        if (e != nullptr && SUCCEEDED(e->GetDefaultAudioEndpoint(eRender, eConsole, &device)))
        {
            LPWSTR s = nullptr;
            if (SUCCEEDED(device->GetId(&s)) && s != nullptr)
            {
                id = s;
                CoTaskMemFree(s);
            }
            device->Release();
        }
        return id;
    }

    std::vector<logic::Device> ListDevices(void* engine, std::vector<DeviceDetails>* details = nullptr)
    {
        std::vector<logic::Device> out;
        uint32_t count = 0;
        if (FAILED(Slot<GetDeviceCountFn>(engine, kGetDeviceCount)(engine, &count)))
            return out;
        for (uint32_t i = 0; i < count && i < 64; i++)
        {
            DeviceDetails d{};
            if (FAILED(Slot<GetDeviceDetailsFn>(engine, kGetDeviceDetails)(engine, i, &d)))
                d = {};
            d.deviceId[255] = d.displayName[255] = L'\0';
            out.push_back({d.deviceId, d.role});
            if (details != nullptr)
                details->push_back(d);
        }
        return out;
    }

    void NoteBound(int index, const DeviceDetails* d)
    {
        s_boundIndex = index;
        wcsncpy_s(s_boundId, d != nullptr ? d->deviceId : L"", _TRUNCATE);
        wcsncpy_s(s_boundName, d != nullptr ? d->displayName : L"", _TRUNCATE);
    }

    // --- Callbacks --------------------------------------------------------------------------------------

    // IXAudio2EngineCallback (2.7): no IUnknown.
    struct EngineCallback
    {
        virtual void __stdcall OnProcessingPassStart() {}
        virtual void __stdcall OnProcessingPassEnd() {}
        virtual void __stdcall OnCriticalError(HRESULT error)
        {
            enhanced::Log("audio: XAudio2 critical error 0x%08lX; the output will be made again", static_cast<unsigned long>(error));
            s_criticalError = true;
            if (s_wake != nullptr)
                SetEvent(s_wake);
        }
    } s_engineCallback;

    struct DeviceClient final : IMMNotificationClient
    {
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
        {
            if (riid == kIidIUnknown || riid == kIidIMMNotificationClient)
            {
                *out = this;
                return S_OK;
            }
            *out = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
        ULONG STDMETHODCALLTYPE Release() override { return 1; }

        HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id) override
        {
            if (flow == eRender && role == eConsole)
            {
                enhanced::LogW(L"audio: Windows' default output is now %s", id != nullptr ? id : L"(none)");
                s_defaultChanged = true;
                SetEvent(s_wake);
            }
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR id, DWORD state) override
        {
            if (state != DEVICE_STATE_ACTIVE && IsBound(id))
                Lost(id, "is no longer active");
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR id) override
        {
            if (IsBound(id))
                Lost(id, "was removed");
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

        // s_boundId is read without the lock here: a torn read only means one needless or one late wake.
        static bool IsBound(LPCWSTR id) { return id != nullptr && logic::SameId(id, s_boundId); }
        static void Lost(LPCWSTR id, const char* what)
        {
            enhanced::LogW(L"audio: the output device %s %hs", id, what);
            s_boundLost = true;
            SetEvent(s_wake);
        }
    } s_deviceClient;

    // --- The rebind -------------------------------------------------------------------------------------

    void DestroyMaster()
    {
        if (s_master != nullptr)
            Slot<DestroyVoiceFn>(s_master, kDestroyVoice)(s_master);
        s_master = nullptr;
    }

    // A failed rebind (under s_lock): what the next try needs again, and a log line for the first failure in a row and
    // every 30th (the worker retries with a growing wait while there is no output).
    bool Failed(const logic::State& st)
    {
        if (st.boundLost)
            s_boundLost = true;
        if (st.criticalError)
            s_criticalError = true;
        return s_failStreak++ % 30 == 0;
    }

    // Makes the real mastering voice again on the device logic::Decide picks, and points our submix voice at it.
    // Returns false when it should be tried again later (no device, or XAudio2 refused).
    bool Rebind(IMMDeviceEnumerator* enumerator)
    {
        AcquireSRWLockExclusive(&s_lock);
        void* engine = s_engine;
        void* proxy = s_proxy;
        int forced = s_forceIndex.exchange(-2);
        logic::State st;
        st.haveGraph = engine != nullptr && proxy != nullptr;
        st.boundId = s_master != nullptr ? s_boundId : L"";
        st.boundLost = s_boundLost.exchange(false) || s_master == nullptr;
        st.criticalError = s_criticalError.exchange(false);
        if (st.criticalError)
            s_needsStart = true;
        st.forced = forced != -2;
        s_defaultChanged = false;
        std::wstring defaultId = DefaultEndpointId(enumerator);
        logic::Reason reason = logic::Decide(st, defaultId);
        if (reason == logic::Reason::None)
        {
            ReleaseSRWLockExclusive(&s_lock);
            return true;
        }

        std::vector<DeviceDetails> details;
        std::vector<logic::Device> devices = ListDevices(engine, &details);
        int index = forced >= 0 ? forced : logic::PickDevice(devices, defaultId);
        if (index < 0 || index >= static_cast<int>(devices.size()))
        {
            if (Failed(st))
                enhanced::Log("audio: no output device to move to (%zu devices, index %d); trying again later",
                              devices.size(), index);
            ReleaseSRWLockExclusive(&s_lock);
            return false;
        }

        // Detach our submix voice first: XAudio2 doesn't destroy a voice other voices still send to.
        VoiceSends none{0, nullptr};
        s_submixSetOutputVoices(proxy, &none);
        DestroyMaster();
        void* master = nullptr;
        HRESULT hr = s_createMasteringVoice(engine, &master, s_channels, s_sampleRate, 0, static_cast<uint32_t>(index), nullptr);
        if (FAILED(hr) && index != 0)
        {
            enhanced::Log("audio: mastering voice on device %d failed (0x%08lX); trying device 0", index,
                         static_cast<unsigned long>(hr));
            index = 0;
            hr = s_createMasteringVoice(engine, &master, s_channels, s_sampleRate, 0, 0, nullptr);
        }
        if (FAILED(hr) || master == nullptr)
        {
            s_failures++;
            NoteBound(-1, nullptr);
            if (Failed(st))
                enhanced::Log("audio: could not make the mastering voice (0x%08lX); no sound until the next try",
                              static_cast<unsigned long>(hr));
            ReleaseSRWLockExclusive(&s_lock);
            return false;
        }
        s_master = master;
        SendDescriptor send{0, master};
        VoiceSends sends{1, &send};
        hr = s_submixSetOutputVoices(proxy, &sends);
        if (FAILED(hr))
        {
            // Not connected: the game would stay silent. Undo, so the next try makes it again (as a lost device).
            DestroyMaster();
            s_failures++;
            NoteBound(-1, nullptr);
            if (Failed(st))
                enhanced::Log("audio: the submix voice could not be connected (0x%08lX); no sound until the next try",
                              static_cast<unsigned long>(hr));
            ReleaseSRWLockExclusive(&s_lock);
            return false;
        }
        if (s_needsStart && SUCCEEDED(Slot<StartEngineFn>(engine, kStartEngine)(engine)))
            s_needsStart = false;
        NoteBound(index, &details[static_cast<size_t>(index)]);
        s_rebinds++;
        s_failStreak = 0;
        enhanced::LogW(L"audio: output moved to device %d, %s (%hs)", index, s_boundName, logic::ReasonName(reason));
        ReleaseSRWLockExclusive(&s_lock);
        return true;
    }

    DWORD WINAPI Worker(void*)
    {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IMMDeviceEnumerator* enumerator = NewEnumerator();
        if (enumerator == nullptr || FAILED(enumerator->RegisterEndpointNotificationCallback(&s_deviceClient)))
            enhanced::Log("audio: no device notifications (MMDeviceEnumerator unavailable); only errors are handled");
        DWORD wait = INFINITE;
        for (;;)
        {
            WaitForSingleObject(s_wake, wait);
            // Windows reports a change once per role and may switch twice in a row: let it settle.
            Sleep(150);
            // A failed try is retried after 2 s, doubling up to a minute; a device change wakes it at once.
            wait = Rebind(enumerator) ? INFINITE : (wait == INFINITE ? 2000 : (wait < 60000 ? wait * 2 : 60000));
        }
    }

    void StartWorker()
    {
        static bool started;
        if (started)
            return;
        started = true;
        if (HANDLE t = CreateThread(nullptr, 0, &Worker, nullptr, 0, nullptr))
            CloseHandle(t);
        else
            enhanced::Log("audio: could not start the device thread (%lu)", GetLastError());
    }

    // --- Voice hooks ------------------------------------------------------------------------------------

    // A NULL send list means "the mastering voice": ours is the submix voice.
    const VoiceSends* Redirect(void* voice, const VoiceSends* sends, VoiceSends& storage, SendDescriptor& send)
    {
        void* proxy = s_proxy;
        if (sends != nullptr || proxy == nullptr || voice == proxy)
            return sends;
        send = {0, proxy};
        storage = {1, &send};
        return &storage;
    }

    HRESULT __stdcall Hook_SourceSetOutputVoices(void* voice, const VoiceSends* sends)
    {
        VoiceSends storage;
        SendDescriptor send;
        return s_sourceSetOutputVoices(voice, Redirect(voice, sends, storage, send));
    }

    HRESULT __stdcall Hook_SubmixSetOutputVoices(void* voice, const VoiceSends* sends)
    {
        VoiceSends storage;
        SendDescriptor send;
        return s_submixSetOutputVoices(voice, Redirect(voice, sends, storage, send));
    }

    void __stdcall Hook_SubmixDestroyVoice(void* voice)
    {
        if (voice == nullptr || voice != s_proxy)
        {
            s_submixDestroyVoice(voice);
            return;
        }
        // The game destroys its mastering voice: ours, then the real one behind it.
        AcquireSRWLockExclusive(&s_lock);
        s_proxy = nullptr;
        s_submixDestroyVoice(voice);
        DestroyMaster();
        NoteBound(-1, nullptr);
        ReleaseSRWLockExclusive(&s_lock);
        enhanced::Log("audio: the game closed its output");
    }

    // --- Engine hooks -----------------------------------------------------------------------------------

    HRESULT __stdcall Hook_CreateSourceVoice(void* engine, void** voice, const WAVEFORMATEX* format, uint32_t flags,
                                             float maxFrequencyRatio, void* callback, const VoiceSends* sends,
                                             const EffectChain* effects)
    {
        VoiceSends storage;
        SendDescriptor send;
        HRESULT hr = s_createSourceVoice(engine, voice, format, flags, maxFrequencyRatio, callback,
                                         engine == s_engine ? Redirect(nullptr, sends, storage, send) : sends, effects);
        if (SUCCEEDED(hr) && voice != nullptr && *voice != nullptr && s_sourceVtable == nullptr)
        {
            auto vt = *reinterpret_cast<void***>(*voice);
            if (PatchSlot(vt, kSetOutputVoices, &Hook_SourceSetOutputVoices, s_sourceSetOutputVoices))
                s_sourceVtable = vt;
            else
                enhanced::Log("audio: could not hook the source voices' SetOutputVoices");
        }
        return hr;
    }

    HRESULT __stdcall Hook_CreateSubmixVoice(void* engine, void** voice, uint32_t channels, uint32_t sampleRate,
                                             uint32_t flags, uint32_t stage, const VoiceSends* sends,
                                             const EffectChain* effects)
    {
        VoiceSends storage;
        SendDescriptor send;
        return s_createSubmixVoice(engine, voice, channels, sampleRate, flags, stage,
                                   engine == s_engine ? Redirect(nullptr, sends, storage, send) : sends, effects);
    }

    HRESULT __stdcall Hook_CreateMasteringVoice(void* engine, void** voice, uint32_t channels, uint32_t sampleRate,
                                                uint32_t flags, uint32_t deviceIndex, const EffectChain* effects)
    {
        auto vanilla = [&] { return s_createMasteringVoice(engine, voice, channels, sampleRate, flags, deviceIndex, effects); };
        if (voice == nullptr || s_proxy != nullptr)
            return vanilla();

        std::wstring defaultId;
        if (IMMDeviceEnumerator* e = NewEnumerator())
        {
            defaultId = DefaultEndpointId(e);
            e->Release();
        }
        std::vector<DeviceDetails> details;
        int index = logic::PickDevice(ListDevices(engine, &details), defaultId);
        if (index < 0)
            index = static_cast<int>(deviceIndex);

        void* master = nullptr;
        HRESULT hr = s_createMasteringVoice(engine, &master, channels, sampleRate, flags, static_cast<uint32_t>(index), nullptr);
        if (FAILED(hr) || master == nullptr)
        {
            enhanced::Log("audio: mastering voice on device %d failed (0x%08lX); the game's own output is used", index,
                         static_cast<unsigned long>(hr));
            return vanilla();
        }
        VoiceDetails vd{};
        Slot<GetVoiceDetailsFn>(master, kGetVoiceDetails)(master, &vd);
        SendDescriptor send{0, master};
        VoiceSends sends{1, &send};
        void* proxy = nullptr;
        hr = s_createSubmixVoice(engine, &proxy, vd.inputChannels, vd.inputSampleRate, 0, logic::kProxyStage, &sends, effects);
        void** vt = proxy != nullptr ? *reinterpret_cast<void***>(proxy) : nullptr;
        if (FAILED(hr) || proxy == nullptr ||
            !PatchSlot(vt, kSetOutputVoices, &Hook_SubmixSetOutputVoices, s_submixSetOutputVoices) ||
            !PatchSlot(vt, kDestroyVoice, &Hook_SubmixDestroyVoice, s_submixDestroyVoice))
        {
            enhanced::Log("audio: our submix voice failed (0x%08lX); the game's own output is used", static_cast<unsigned long>(hr));
            if (proxy != nullptr)
                Slot<DestroyVoiceFn>(proxy, kDestroyVoice)(proxy);
            Slot<DestroyVoiceFn>(master, kDestroyVoice)(master);
            return vanilla();
        }
        s_submixVtable = vt;

        AcquireSRWLockExclusive(&s_lock);
        s_master = master;
        s_channels = vd.inputChannels;
        s_sampleRate = vd.inputSampleRate;
        NoteBound(index, index < static_cast<int>(details.size()) ? &details[static_cast<size_t>(index)] : nullptr);
        s_engine = engine;
        s_proxy = proxy;
        ReleaseSRWLockExclusive(&s_lock);
        if (FAILED(Slot<RegisterForCallbacksFn>(engine, kRegisterForCallbacks)(engine, &s_engineCallback)))
            enhanced::Log("audio: no XAudio2 engine callback; critical errors are not handled");
        *voice = proxy;
        enhanced::LogW(L"audio: the game plays on device %d of %zu, %s (%u channels, %u Hz; asked for device %u); it follows "
                       L"Windows' default output", index, details.size(), s_boundName, vd.inputChannels,
                       vd.inputSampleRate, deviceIndex);
        StartWorker();
        return S_OK;
    }

    // The game lets go of the engine (at exit): its voices are gone with it, so ours are forgotten before a device
    // change could reach them.
    ULONG __stdcall Hook_EngineRelease(void* engine)
    {
        if (engine != s_engine)
            return s_engineRelease(engine);
        // Not under s_lock: the last release may destroy the voices through Hook_SubmixDestroyVoice, which takes it.
        ULONG left = s_engineRelease(engine);
        if (left == 0)
        {
            AcquireSRWLockExclusive(&s_lock);
            s_proxy = nullptr;
            s_master = nullptr;
            s_engine = nullptr;
            NoteBound(-1, nullptr);
            ReleaseSRWLockExclusive(&s_lock);
            enhanced::Log("audio: the game released its XAudio2 engine");
        }
        return left;
    }

    void HookEngine(void* engine)
    {
        auto vt = *reinterpret_cast<void***>(engine);
        if (s_engineVtable == vt)
            return;
        bool ok = PatchSlot(vt, kCreateSourceVoice, &Hook_CreateSourceVoice, s_createSourceVoice) &&
                  PatchSlot(vt, kCreateSubmixVoice, &Hook_CreateSubmixVoice, s_createSubmixVoice) &&
                  PatchSlot(vt, kCreateMasteringVoice, &Hook_CreateMasteringVoice, s_createMasteringVoice) &&
                  PatchSlot(vt, kRelease, &Hook_EngineRelease, s_engineRelease);
        if (ok)
            s_engineVtable = vt;
        enhanced::Log("audio: XAudio2 2.7 engine hooks: %s", ok ? "ok" : "FAILED (the game's own output is used)");
    }

    HRESULT WINAPI Hook_CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID iid, LPVOID* out)
    {
        HRESULT hr = s_realCoCreateInstance(clsid, outer, context, iid, out);
        if (SUCCEEDED(hr) && out != nullptr && *out != nullptr && iid == kIidIXAudio2 &&
            (clsid == kClsidXAudio2 || clsid == kClsidXAudio2Debug))
            HookEngine(*out);
        return hr;
    }
}

namespace enhanced
{
    void InstallAudioFollow()
    {
        s_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        s_realCoCreateInstance = reinterpret_cast<decltype(&CoCreateInstance)>(HookImport(
            GetModuleHandleW(nullptr), "ole32.dll", "CoCreateInstance", reinterpret_cast<void*>(&Hook_CoCreateInstance)));
        bool installed = s_realCoCreateInstance != nullptr && s_wake != nullptr;
        Log("audio: CoCreateInstance hook: %s", installed ? "ok" : "FAILED");
    }

    void AudioTest(int op, int index, char* message, size_t size)
    {
        if (op == 1 || op == 2)
        {
            unsigned before = s_rebinds;
            s_forceIndex = op == 2 ? index : -1;
            if (s_wake != nullptr)
                SetEvent(s_wake);
            for (int i = 0; i < 100 && s_rebinds == before && s_forceIndex != -2; i++)
                Sleep(20);
            // Not taken (no output yet, or the hooks failed): withdraw it, or a later real device change would be
            // treated as this test.
            int pending = op == 2 ? index : -1;
            s_forceIndex.compare_exchange_strong(pending, -2);
            Sleep(30);
        }
        AcquireSRWLockShared(&s_lock);
        void* engine = s_engine;
        PerformanceData perf{};
        uint32_t count = 0;
        if (engine != nullptr && s_proxy != nullptr)
        {
            Slot<GetPerformanceDataFn>(engine, kGetPerformanceData)(engine, &perf);
            Slot<GetDeviceCountFn>(engine, kGetDeviceCount)(engine, &count);
        }
        std::snprintf(message, size, "%s dev %d/%u rebinds %u fail %u src %u/%u cyc %s", s_proxy != nullptr ? "on" : "off",
                      s_boundIndex, count, static_cast<unsigned>(s_rebinds), static_cast<unsigned>(s_failures),
                      perf.activeSourceVoiceCount, perf.totalSourceVoiceCount, perf.audioCyclesSinceLastQuery > 0 ? "y" : "n");
        ReleaseSRWLockShared(&s_lock);
    }
}
