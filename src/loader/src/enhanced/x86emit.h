#pragma once

// A small x86 (32-bit) code emitter for hook trampolines. The trampolines are written as bytes at run
// time rather than as inline assembly, so they come out the same with MSVC and MinGW. Only the
// instructions the hooks use are here. Emitter writes into a caller-supplied buffer at a known
// address, so relative branches can be computed as it goes; it has no Windows dependencies and is
// covered by test/itembox_test.cpp.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace enhanced::x86
{
    enum Reg : uint8_t
    {
        Eax = 0,
        Ecx = 1,
        Edx = 2,
        Ebx = 3,
        Esp = 4,
        Ebp = 5,
        Esi = 6,
        Edi = 7,
    };

    // Condition codes (the low nibble of 0F 8x / 7x).
    enum Cond : uint8_t
    {
        Jz = 0x4,
        Jnz = 0x5,
        Js = 0x8,
        Jns = 0x9,
        Jl = 0xC,
        Jge = 0xD,
    };

    inline int32_t Rel32(uintptr_t from, size_t instructionSize, uintptr_t to)
    {
        return static_cast<int32_t>(static_cast<uint32_t>(to) - static_cast<uint32_t>(from + instructionSize));
    }

    class Emitter
    {
    public:
        // buf is where the code is written; address is where it will run (the same for in-place code).
        Emitter(uint8_t* buf, size_t capacity, uintptr_t address) : buf_(buf), cap_(capacity), address_(address) {}

        uintptr_t Start() const { return address_; }
        uintptr_t Here() const { return address_ + pos_; }
        size_t Size() const { return pos_; }
        bool Overflowed() const { return overflow_; }
        const uint8_t* Data() const { return buf_; }

        void Byte(uint8_t b)
        {
            if (pos_ < cap_)
                buf_[pos_] = b;
            else
                overflow_ = true;
            pos_++;
        }
        void Bytes(const uint8_t* p, size_t n)
        {
            for (size_t i = 0; i < n; i++)
                Byte(p[i]);
        }
        void Dword(uint32_t v)
        {
            for (int i = 0; i < 4; i++)
                Byte(static_cast<uint8_t>(v >> (8 * i)));
        }

        void Pushad() { Byte(0x60); }
        void Popad() { Byte(0x61); }
        void Pushfd() { Byte(0x9C); }
        void Popfd() { Byte(0x9D); }
        void Push(Reg r) { Byte(static_cast<uint8_t>(0x50 + r)); }
        void Pop(Reg r) { Byte(static_cast<uint8_t>(0x58 + r)); }
        void PushImm(uint32_t v)
        {
            Byte(0x68);
            Dword(v);
        }
        // push dword ptr [esp+disp] (disp8 up to 0x7F, disp32 above: a disp8 is sign-extended)
        void PushEspDisp(uint32_t disp)
        {
            Byte(0xFF);
            if (disp <= 0x7F)
            {
                Byte(0x74);
                Byte(0x24);
                Byte(static_cast<uint8_t>(disp));
            }
            else
            {
                Byte(0xB4);
                Byte(0x24);
                Dword(disp);
            }
        }
        // push dword ptr [base+disp32] (base != esp)
        void PushMem(Reg base, int32_t disp)
        {
            Byte(0xFF);
            Byte(static_cast<uint8_t>(0xB0 | base));
            Dword(static_cast<uint32_t>(disp));
        }
        // mov dword ptr [base+disp32], src (base != esp)
        void MovMemReg(Reg base, int32_t disp, Reg src)
        {
            Byte(0x89);
            Byte(static_cast<uint8_t>(0x80 | (src << 3) | base));
            Dword(static_cast<uint32_t>(disp));
        }
        // mov dword ptr [esp+disp8], imm32
        void MovEspDispImm(uint8_t disp, uint32_t v)
        {
            Byte(0xC7);
            Byte(0x44);
            Byte(0x24);
            Byte(disp);
            Dword(v);
        }
        // mov dword ptr [base+disp8], imm32 (base != esp)
        void MovMemImm(Reg base, int8_t disp, uint32_t v)
        {
            Byte(0xC7);
            Byte(static_cast<uint8_t>(0x40 | base));
            Byte(static_cast<uint8_t>(disp));
            Dword(v);
        }
        // mov reg, imm32
        void MovRegImm(Reg r, uint32_t v)
        {
            Byte(static_cast<uint8_t>(0xB8 + r));
            Dword(v);
        }
        // mov byte ptr [address], imm8
        void MovByteAbs(uintptr_t address, uint8_t v)
        {
            Byte(0xC6);
            Byte(0x05);
            Dword(static_cast<uint32_t>(address));
            Byte(v);
        }
        // cmp byte ptr [address], imm8
        void CmpByteAbs(uintptr_t address, uint8_t v)
        {
            Byte(0x80);
            Byte(0x3D);
            Dword(static_cast<uint32_t>(address));
            Byte(v);
        }
        // cmp eax, imm8
        void CmpEaxImm8(int8_t v)
        {
            Byte(0x83);
            Byte(0xF8);
            Byte(static_cast<uint8_t>(v));
        }
        // test r, r
        void Test(Reg r)
        {
            Byte(0x85);
            Byte(static_cast<uint8_t>(0xC0 | (r << 3) | r));
        }
        // lea ecx, [esp+disp] (disp8 up to 0x7F, disp32 above: a disp8 is sign-extended)
        void LeaEcxEsp(uint32_t disp)
        {
            Byte(0x8D);
            if (disp <= 0x7F)
            {
                Byte(0x4C);
                Byte(0x24);
                Byte(static_cast<uint8_t>(disp));
            }
            else
            {
                Byte(0x8C);
                Byte(0x24);
                Dword(disp);
            }
        }
        void AddEsp(uint8_t n)
        {
            Byte(0x83);
            Byte(0xC4);
            Byte(n);
        }
        void Ret() { Byte(0xC3); }
        void Ret(uint16_t n)
        {
            Byte(0xC2);
            Byte(static_cast<uint8_t>(n));
            Byte(static_cast<uint8_t>(n >> 8));
        }

        void Call(uintptr_t target)
        {
            uintptr_t at = Here();
            Byte(0xE8);
            Dword(static_cast<uint32_t>(Rel32(at, 5, target)));
        }
        void Jmp(uintptr_t target)
        {
            uintptr_t at = Here();
            Byte(0xE9);
            Dword(static_cast<uint32_t>(Rel32(at, 5, target)));
        }
        void Jcc(Cond cc, uintptr_t target)
        {
            uintptr_t at = Here();
            Byte(0x0F);
            Byte(static_cast<uint8_t>(0x80 | cc));
            Dword(static_cast<uint32_t>(Rel32(at, 6, target)));
        }

        // A forward branch whose target is set later with Bind. Returns a label.
        size_t JccForward(Cond cc)
        {
            Byte(0x0F);
            Byte(static_cast<uint8_t>(0x80 | cc));
            size_t label = pos_;
            Dword(0);
            return label;
        }
        size_t JmpForward()
        {
            Byte(0xE9);
            size_t label = pos_;
            Dword(0);
            return label;
        }
        void Bind(size_t label)
        {
            int32_t rel = static_cast<int32_t>(pos_ - (label + 4));
            if (label + 4 <= cap_)
                std::memcpy(buf_ + label, &rel, 4);
        }

    private:
        uint8_t* buf_;
        size_t cap_;
        uintptr_t address_;
        size_t pos_ = 0;
        bool overflow_ = false;
    };

    // The bytes of `jmp target` (or `call target`) at `site`, padded with NOPs to `length` bytes.
    inline size_t BranchAt(uint8_t* out, size_t length, uintptr_t site, uintptr_t target, bool call)
    {
        if (length < 5)
            return 0;
        out[0] = call ? 0xE8 : 0xE9;
        int32_t rel = Rel32(site, 5, target);
        std::memcpy(out + 1, &rel, 4);
        for (size_t i = 5; i < length; i++)
            out[i] = 0x90;
        return length;
    }

    // The bytes of `jcc target` (6 bytes) at `site`, padded with NOPs to `length` bytes.
    inline size_t JccAt(uint8_t* out, size_t length, uintptr_t site, Cond cc, uintptr_t target)
    {
        if (length < 6)
            return 0;
        out[0] = 0x0F;
        out[1] = static_cast<uint8_t>(0x80 | cc);
        int32_t rel = Rel32(site, 6, target);
        std::memcpy(out + 2, &rel, 4);
        for (size_t i = 6; i < length; i++)
            out[i] = 0x90;
        return length;
    }
}
