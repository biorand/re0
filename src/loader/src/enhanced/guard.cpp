#include "guard.h"

#ifdef _MSC_VER

namespace enhanced
{
    bool GuardedCall(void (*fn)(void* ctx), void* ctx, DWORD* code)
    {
        __try
        {
            fn(ctx);
            return true;
        }
        __except (code != nullptr ? (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }
}

#else

// x86 SEH by hand, for GCC. A frame is pushed on the thread's handler chain (fs:[0]). On an
// exception, the handler does what __except does: RtlUnwind runs the unwind handlers of the frames
// above ours (game code with its own __try/__finally) and pops them, then the handler jumps back
// into GuardedCall with __builtin_longjmp, which restores ebp/esp and resumes after the setjmp.

#if !defined(__i386__)
#error "guard.cpp: the GCC implementation is for 32-bit x86 only."
#endif

namespace
{
    struct GuardFrame
    {
        EXCEPTION_REGISTRATION_RECORD record; // must be first: the handler gets a pointer to it
        void* jump[5];                        // __builtin_setjmp buffer
        DWORD code;
    };

    // fs:[0] is the head of the thread's SEH chain (NT_TIB::ExceptionList).
    EXCEPTION_REGISTRATION_RECORD* ChainHead()
    {
        EXCEPTION_REGISTRATION_RECORD* head;
        asm volatile("movl %%fs:0, %0" : "=r"(head));
        return head;
    }

    void SetChainHead(EXCEPTION_REGISTRATION_RECORD* head)
    {
        asm volatile("movl %0, %%fs:0" : : "r"(head) : "memory");
    }

    EXCEPTION_DISPOSITION NTAPI GuardHandler(EXCEPTION_RECORD* record, void* establisher, CONTEXT*, void*)
    {
        // Called again with these flags while a handler further out unwinds past us: nothing to do.
        if ((record->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) != 0)
            return ExceptionContinueSearch;

        // The x86 RtlUnwind does not preserve ebx/esi/edi, so keep the frame pointer in memory.
        GuardFrame* volatile frame = static_cast<GuardFrame*>(establisher);
        frame->code = record->ExceptionCode;
        RtlUnwind(establisher, nullptr, record, nullptr);
        __builtin_longjmp(frame->jump, 1);
    }
}

namespace enhanced
{
    // noinline: __builtin_setjmp must stay in its own frame.
    __attribute__((noinline)) bool GuardedCall(void (*fn)(void* ctx), void* ctx, DWORD* code)
    {
        GuardFrame frame;
        frame.code = 0;
        frame.record.Handler = reinterpret_cast<PEXCEPTION_ROUTINE>(GuardHandler);
        frame.record.Next = ChainHead();
        if (__builtin_setjmp(frame.jump) == 0)
        {
            SetChainHead(&frame.record);
            fn(ctx);
            SetChainHead(frame.record.Next);
            return true;
        }
        // Back from GuardHandler. RtlUnwind left our record at the head of the chain.
        SetChainHead(frame.record.Next);
        if (code != nullptr)
            *code = frame.code;
        return false;
    }
}

#endif
