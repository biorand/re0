// interop.h (biorand/re0#184): the calls it makes use the convention the game's code expects. The functions here
// stand in for the exe's: interop::call needs a constant address, so the tests go through the same code with the
// address given at run time, and only check that interop::call itself compiles.

#include "interop/interop.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    int s_failures;

    void Check(bool ok, const char* what)
    {
        if (!ok)
        {
            std::fprintf(stderr, "FAIL: %s\n", what);
            s_failures++;
        }
    }

    struct Counter
    {
        void** vtbl;
        int value;

        int add(int n);
        float scaled(float f) const;
        bool above(int n);
    };

    // Not inlined, so they are real __thiscall functions with their own address.
#if defined(_MSC_VER)
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

    NOINLINE int Counter::add(int n)
    {
        value += n;
        return value;
    }

    NOINLINE float Counter::scaled(float f) const
    {
        return value * f;
    }

    NOINLINE bool Counter::above(int n)
    {
        return value > n;
    }

    NOINLINE int Sum(int a, short b, float c)
    {
        return a + b + static_cast<int>(c);
    }

    // The code address of a non-virtual member function (the first word of the member pointer, as the exe's
    // addresses would be).
    template <class F>
    uintptr_t CodeAddress(F f)
    {
        uintptr_t address;
        std::memcpy(&address, &f, sizeof(address));
        return address;
    }

    // interop::call has to compile with each kind of wrapper; this is never run.
    [[maybe_unused]] int CompileOnly(Counter* c, const Counter* k)
    {
        int a = interop::call<0x1000, &Counter::add>(c, 1);
        float b = interop::call<0x1000, &Counter::scaled>(k, 1.0f);
        int s = interop::call<0x1000, &Sum>(1, short{2}, 3.0f);
        return a + static_cast<int>(b) + s;
    }
}

int main()
{
    using interop::detail::Traits;

    Counter c{nullptr, 5};
    Check(Traits<decltype(&Counter::add)>::invoke(CodeAddress(&Counter::add), &c, 3) == 8, "a __thiscall member");
    Check(c.value == 8, "a __thiscall member gets its this");
    Check(Traits<decltype(&Counter::scaled)>::invoke(CodeAddress(&Counter::scaled), &c, 0.5f) == 4.0f,
          "a const __thiscall member with a float");
    Check(Traits<decltype(&Sum)>::invoke(reinterpret_cast<uintptr_t>(&Sum), 1, short{2}, 3.5f) == 6, "a __cdecl function");

    // A vtable whose slot +0x08 is above.
    uintptr_t vtable[3] = {0, 0, CodeAddress(&Counter::above)};
    c.vtbl = reinterpret_cast<void**>(vtable);
    Check(interop::vcall<0x08, &Counter::above>(&c, 7), "a virtual call through slot +0x08 (8 > 7)");
    Check(!interop::vcall<0x08, &Counter::above>(&c, 8), "a virtual call through slot +0x08 (8 > 8)");

    int global = 42;
    Check(&interop::ref<int>(reinterpret_cast<uintptr_t>(&global)) == &global, "ref");

    if (s_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", s_failures);
        return 1;
    }
    std::printf("all passed\n");
    return 0;
}
