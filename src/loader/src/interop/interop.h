#pragma once

// Calling into re0hd.exe. Addresses are for the Jan 28 2025 build (image base 0x400000, no ASLR); see the wiki's
// Executable page.
//
// A wrapper of game/ or mt/ is a declaration with a doc comment and an @address tag in the header, and a one-line
// body in the .cpp that calls the exe:
//
//     /// Fades in over 0.5 s, turns the title's GUI on and moves to state 6.
//     /// @address 0x5EDA00
//     void movieToPressStart();
//
//     void uGUITitle::movieToPressStart() { interop::call<0x5EDA00, &uGUITitle::movieToPressStart>(this); }
//
// The call takes its signature from the wrapper itself: the return type, the parameter types and the calling
// convention (a member function is __thiscall, a free function __cdecl). When the function is implemented in C++ one
// day, the body replaces the call and nothing else changes.
//
// There is no __stdcall support yet. Add it when the first wrapper needs one, and check it with both compilers: GCC
// treats the calling convention as an attribute of the function type, and whether a template can match on it there
// is untested. With MSVC, a __stdcall wrapper given to call doesn't compile (it matches none of the cases below).

#include <cstddef>
#include <cstdint>
#include <utility>

namespace interop
{
    namespace detail
    {
        template <class F>
        struct Traits;

        template <class R, class... A>
        struct Traits<R (*)(A...)>
        {
            static R invoke(uintptr_t address, A... args)
            {
                return reinterpret_cast<R(__cdecl*)(A...)>(address)(args...);
            }
        };

        template <class R, class C, class... A>
        struct Traits<R (C::*)(A...)>
        {
            static R invoke(uintptr_t address, C* self, A... args)
            {
                return reinterpret_cast<R(__thiscall*)(C*, A...)>(address)(self, args...);
            }
        };

        template <class R, class C, class... A>
        struct Traits<R (C::*)(A...) const>
        {
            static R invoke(uintptr_t address, const C* self, A... args)
            {
                return reinterpret_cast<R(__thiscall*)(const C*, A...)>(address)(self, args...);
            }
        };

        template <class F>
        struct Vtable;

        template <class R, class C, class... A>
        struct Vtable<R (C::*)(A...)>
        {
            static R invoke(size_t offset, C* self, A... args)
            {
                auto vtable = *reinterpret_cast<uintptr_t* const*>(self);
                return Traits<R (C::*)(A...)>::invoke(vtable[offset / sizeof(uintptr_t)], self, args...);
            }
        };

        template <class R, class C, class... A>
        struct Vtable<R (C::*)(A...) const>
        {
            static R invoke(size_t offset, const C* self, A... args)
            {
                auto vtable = *reinterpret_cast<uintptr_t* const*>(self);
                return Traits<R (C::*)(A...) const>::invoke(vtable[offset / sizeof(uintptr_t)], self, args...);
            }
        };
    }

    // Calls the exe's function at Address with the signature and calling convention of F, the wrapper being
    // written. The arguments are passed as F's parameter types.
    template <uintptr_t Address, auto F, class... Args>
    decltype(auto) call(Args&&... args)
    {
        return detail::Traits<decltype(F)>::invoke(Address, std::forward<Args>(args)...);
    }

    // Calls a virtual function of the exe through the object's vtable: Offset is the slot's byte offset in the
    // vtable (vtable +0x44 is slot 17), F the member function wrapper whose signature it has.
    template <size_t Offset, auto F, class Self, class... Args>
    decltype(auto) vcall(Self* self, Args&&... args)
    {
        static_assert(Offset % sizeof(uintptr_t) == 0, "a vtable slot's offset is a multiple of 4");
        return detail::Vtable<decltype(F)>::invoke(Offset, self, std::forward<Args>(args)...);
    }

    // A global of the exe.
    template <class T>
    T& ref(uintptr_t address)
    {
        return *reinterpret_cast<T*>(address);
    }

}
