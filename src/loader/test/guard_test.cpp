// Tests GuardedCall (src/guard.cpp), the SEH guard around game reads. Windows only; under Linux run
// it with Wine.

#include "enhanced/guard.h"

#include <cstdint>
#include <cstdio>

namespace
{
    int s_failures = 0;

    void Check(bool ok, const char* what)
    {
        if (!ok)
        {
            std::printf("FAIL: %s\n", what);
            s_failures++;
        }
    }

    EXCEPTION_REGISTRATION_RECORD* ExceptionList()
    {
#ifdef _MSC_VER
        return reinterpret_cast<NT_TIB*>(NtCurrentTeb())->ExceptionList;
#else
        EXCEPTION_REGISTRATION_RECORD* head;
        asm volatile("movl %%fs:0, %0" : "=r"(head));
        return head;
#endif
    }

    void SetExceptionList(EXCEPTION_REGISTRATION_RECORD* head)
    {
#ifdef _MSC_VER
        reinterpret_cast<NT_TIB*>(NtCurrentTeb())->ExceptionList = head;
#else
        asm volatile("movl %0, %%fs:0" : : "r"(head) : "memory");
#endif
    }

    // Keeps the compiler from proving the pointer null and dropping the read.
    int Read(volatile int* p)
    {
        return *p;
    }
    volatile int* volatile s_bad = nullptr;

#ifndef _MSC_VER
    // A frame like the ones game code registers for its own __try/__finally: it must see the unwind
    // and be popped from the chain. (MSVC links tests with /SAFESEH, which would reject this handler;
    // there __except does the unwinding itself.)
    int s_unwinds = 0;

    EXCEPTION_DISPOSITION NTAPI CountUnwinds(EXCEPTION_RECORD* record, void*, CONTEXT*, void*)
    {
        if ((record->ExceptionFlags & EXCEPTION_UNWINDING) != 0)
            s_unwinds++;
        return ExceptionContinueSearch;
    }

    __attribute__((noinline)) void FaultInsideFrame()
    {
        EXCEPTION_REGISTRATION_RECORD record;
        record.Handler = reinterpret_cast<PEXCEPTION_ROUTINE>(CountUnwinds);
        record.Next = ExceptionList();
        SetExceptionList(&record);
        Read(s_bad);
        SetExceptionList(record.Next);
    }

    // The game calls our hooks with only 4-byte stack alignment, and the DLL and this test are built
    // for that (-mincoming-stack-boundary=2). Calls fn with esp at the given offset below a 16-byte
    // boundary, so the guard runs from a frame entered the way the game enters a hook.
    __attribute__((noinline)) int CallWithStackOffset(int (*fn)(), unsigned offset)
    {
        int result;
        asm volatile(
            "movl %%esp, %%esi\n\t"
            "andl $-16, %%esp\n\t"
            "subl %2, %%esp\n\t"
            "call *%1\n\t"
            "movl %%esi, %%esp\n\t"
            : "=a"(result)
            : "r"(fn), "r"(offset)
            : "esi", "ecx", "edx", "memory", "cc");
        return result;
    }

    EXCEPTION_REGISTRATION_RECORD* s_chain = nullptr;
    volatile float s_one = 1.0f;

    // 16-byte aligned locals around and inside the guard make GCC realign the frames.
    __attribute__((noinline)) int FaultFromMisalignedEntry()
    {
        alignas(16) volatile float outer[4] = {s_one, 2.0f, 3.0f, 4.0f};
        DWORD code = 0;
        bool ok = enhanced::Guarded([&]
        {
            alignas(16) volatile float inner[4] = {outer[0], outer[1], outer[2], outer[3]};
            if ((reinterpret_cast<uintptr_t>(&inner) & 15) == 0)
                Read(s_bad);
        }, &code);
        if ((reinterpret_cast<uintptr_t>(&outer) & 15) != 0)
            return 1; // the frame was not realigned
        if (ok || code != EXCEPTION_ACCESS_VIOLATION)
            return 2; // no fault caught (or the inner frame was not realigned)
        if (ExceptionList() != s_chain)
            return 3;
        if (outer[0] != 1.0f || outer[3] != 4.0f)
            return 4;
        return 0;
    }
#endif
}

int main()
{
    auto chain = ExceptionList();

    int value = 0;
    Check(enhanced::Guarded([&] { value = 42; }), "a call that does not fault returns true");
    Check(value == 42, "the call runs");
    Check(ExceptionList() == chain, "the chain is restored after a normal return");

    DWORD code = 0;
    Check(!enhanced::Guarded([&] { value = Read(s_bad); }, &code), "a null read returns false");
    Check(code == EXCEPTION_ACCESS_VIOLATION, "the exception code is an access violation");
    Check(ExceptionList() == chain, "the chain is restored after a fault");

    Check(enhanced::GuardedOr(-1, [&] { return Read(s_bad); }) == -1, "GuardedOr returns the fallback on a fault");
    Check(enhanced::GuardedOr(-1, [&] { return 7; }) == 7, "GuardedOr returns the result");

    bool inner = true;
    Check(enhanced::Guarded([&] { inner = enhanced::Guarded([&] { Read(s_bad); }); }), "the outer guard sees no fault");
    Check(!inner, "the inner guard catches the fault");
    Check(ExceptionList() == chain, "the chain is restored after nested guards");

    code = 0;
    Check(!enhanced::Guarded([&] { RaiseException(0xE0001234, 0, 0, nullptr); }, &code), "RaiseException is caught");
    Check(code == 0xE0001234, "the raised code is reported");

    // Locals in callee-saved registers survive the jump back.
    int a = 1, b = 2, c = 3;
    for (int i = 0; i < 1000; i++)
    {
        enhanced::Guarded([&] { Read(s_bad); });
        a += 1;
        b += 2;
        c += 3;
    }
    Check(a == 1001 && b == 2002 && c == 3003, "locals survive repeated faults");
    Check(ExceptionList() == chain, "the chain is restored after repeated faults");

#ifndef _MSC_VER
    s_chain = chain;
    for (unsigned offset = 0; offset < 16; offset += 4)
    {
        char what[96];
        int result = CallWithStackOffset(FaultFromMisalignedEntry, offset);
        // The call pushes the return address, so the callee starts with esp % 16 == (12 - offset) % 16.
        std::snprintf(what, sizeof(what), "a guard entered with esp %% 16 == %u works (error %d)", (28 - offset) % 16, result);
        Check(result == 0, what);
    }

    s_unwinds = 0;
    Check(!enhanced::Guarded([] { FaultInsideFrame(); }), "a fault inside an inner SEH frame is caught");
    Check(s_unwinds == 1, "the inner frame is unwound once");
    Check(ExceptionList() == chain, "the inner frame is popped from the chain");
#endif

    if (s_failures != 0)
    {
        std::printf("%d failure(s)\n", s_failures);
        return 1;
    }
    std::printf("guard_test: all passed\n");
    return 0;
}
