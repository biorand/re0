#pragma once

#include <windows.h>

#include <memory>
#include <optional>
#include <type_traits>

namespace enhanced
{
    // Calls fn(ctx). Returns true if it returned, or false if it raised a structured exception
    // (an access violation in a game read, for example), after unwinding the frames it left behind.
    // code (optional) receives the exception code. This is __try/__except (EXCEPTION_EXECUTE_HANDLER)
    // for both MSVC and MinGW: GCC has no SEH keywords, so guard.cpp registers an x86 SEH frame itself.
    // Destructors of C++ objects inside fn are not run when it faults, as with __except.
    bool GuardedCall(void (*fn)(void* ctx), void* ctx, DWORD* code = nullptr);

    // Guarded([&] { ... }): runs the lambda under GuardedCall.
    template <class F>
    bool Guarded(F&& fn, DWORD* code = nullptr)
    {
        using Fn = std::remove_reference_t<F>;
        return GuardedCall([](void* ctx) { (*static_cast<Fn*>(ctx))(); },
                           const_cast<void*>(static_cast<const void*>(std::addressof(fn))), code);
    }

    // GuardedResult([&] { ...; return value; }): the lambda's result, or std::nullopt if it faulted.
    template <class F>
    auto GuardedResult(F&& fn, DWORD* code = nullptr) -> std::optional<std::invoke_result_t<F&>>
    {
        std::optional<std::invoke_result_t<F&>> result;
        Guarded([&] { result = fn(); }, code);
        return result;
    }

    // GuardedOr(fallback, [&] { ...; return value; }): the lambda's result, or fallback if it faulted.
    template <class T, class F>
    T GuardedOr(T fallback, F&& fn, DWORD* code = nullptr)
    {
        return GuardedResult(std::forward<F>(fn), code).value_or(fallback);
    }
}
