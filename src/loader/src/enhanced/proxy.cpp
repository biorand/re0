// Forwards the dinput8.dll exports to the system dinput8.dll.

#include "loader.h"
#include "log.h"

#include <objbase.h>

namespace
{
    HMODULE s_real;

    FARPROC GetReal(const char* name)
    {
        if (s_real == nullptr)
        {
            wchar_t path[MAX_PATH];
            UINT n = GetSystemDirectoryW(path, MAX_PATH);
            if (n == 0 || n > MAX_PATH - 14)
                return nullptr;
            lstrcatW(path, L"\\dinput8.dll");
            s_real = LoadLibraryW(path);
            if (s_real == nullptr)
            {
                enhanced::LogW(L"error: could not load %s (%lu)", path, GetLastError());
                return nullptr;
            }
            enhanced::LogW(L"loaded %s", path);
        }
        auto proc = GetProcAddress(s_real, name);
        if (proc == nullptr)
            enhanced::Log("error: system dinput8.dll has no export %s", name);
        return proc;
    }

    template <typename T>
    T Real(const char* name)
    {
        return reinterpret_cast<T>(GetReal(name));
    }
}

extern "C"
{
    HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE inst, DWORD version, REFIID riid, void** out, IUnknown* outer)
    {
        // Fallback in case the GetSystemTimeAsFileTime hook could not be installed.
        enhanced::RunDeferredInit();
        using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);
        static auto fn = Real<Fn>("DirectInput8Create");
        if (fn == nullptr)
            return E_FAIL;
        HRESULT hr = fn(inst, version, riid, out, outer);
        enhanced::Log("DirectInput8Create(version 0x%lX) = 0x%08lX", version, static_cast<unsigned long>(hr));
        if (SUCCEEDED(hr) && out != nullptr && *out != nullptr)
            enhanced::OnDirectInputCreated(*out);
        return hr;
    }

    HRESULT WINAPI Proxy_DllCanUnloadNow()
    {
        using Fn = HRESULT(WINAPI*)();
        static auto fn = Real<Fn>("DllCanUnloadNow");
        return fn != nullptr ? fn() : S_FALSE;
    }

    HRESULT WINAPI Proxy_DllGetClassObject(REFCLSID clsid, REFIID riid, void** out)
    {
        using Fn = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
        static auto fn = Real<Fn>("DllGetClassObject");
        return fn != nullptr ? fn(clsid, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
    }

    HRESULT WINAPI Proxy_DllRegisterServer()
    {
        using Fn = HRESULT(WINAPI*)();
        static auto fn = Real<Fn>("DllRegisterServer");
        return fn != nullptr ? fn() : E_FAIL;
    }

    HRESULT WINAPI Proxy_DllUnregisterServer()
    {
        using Fn = HRESULT(WINAPI*)();
        static auto fn = Real<Fn>("DllUnregisterServer");
        return fn != nullptr ? fn() : E_FAIL;
    }

    const void* WINAPI Proxy_GetdfDIJoystick()
    {
        using Fn = const void*(WINAPI*)();
        static auto fn = Real<Fn>("GetdfDIJoystick");
        return fn != nullptr ? fn() : nullptr;
    }
}
