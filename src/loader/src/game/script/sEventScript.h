#pragma once

// prog\game\script\sEventScript.cpp: the path is a guess. The room scripts' manager: it holds the room's triggers,
// the 8 script threads (EV_CONTEXT) and the op table (see the Room-Script-Format and Co-op wiki pages). The ops are
// cEventCmd's (game/event/cEventCmd.h).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::script
{
    /// A script thread: 8 of them run the room's trigger scripts.
    struct EV_CONTEXT
    {
        uint8_t mActive; ///< +0x00, 0: the slot is free (0x57F6F0 takes such a slot).
        uint8_t _01[0x04 - 0x01];
        int32_t mRoom;        ///< +0x04, the room of its trigger (0x57F840 compares it).
        uint8_t* mpScript;    ///< +0x08
        int32_t mPc;          ///< +0x0C, the offset of the current op.
        uint8_t _10[0x30 - 0x10];
        float mResult;        ///< +0x30, SubAreaCheck & co. write 0 / 1.
        int16_t mTrigger;     ///< +0x34, the trigger index.
        uint8_t _36[0x38 - 0x36];
        int32_t mStep;        ///< +0x38, 0 at the op's first call.
        int32_t mCallPc[6];   ///< +0x3C, gosub's return pcs (0x576850).
        int32_t mCallDepth;   ///< +0x54
        int32_t mCallA[7];    ///< +0x58, cleared by gosub for the new level.
        uint16_t mCallB[7];   ///< +0x74, 0xFFFF for a new level.
        uint8_t _82[0x88 - 0x82];
    };

    class sEventScript
    {
    public:
        /// A trigger's record.
        struct Record
        {
            uint32_t mType; ///< +0x00, its condition (an index into sConditions).
            uint8_t _04[0x08 - 0x04];
            uint32_t mParam1;  ///< +0x08
            uint32_t mSubject; ///< +0x0C, big-endian: who sets it off (0x20000 controlled, 0x30000 partner).
        };

        /// An op: its handler returns 0 to yield, 1 for the next op.
        struct Op
        {
            int(__cdecl* mpHandler)(EV_CONTEXT* thread); ///< +0x00
            const char* mpSignature;                ///< +0x04, its arguments.
            const char* mpName;                     ///< +0x08
        };

        using Condition = uint32_t(__cdecl*)(int room, Record* record);

        static constexpr int kOpCount = 314;
        static constexpr int kThreadCount = 8;

        /// Starts trigger index of room (condition type) unless it already runs: its thread, or 0.
        /// @address 0x57F800
        uint32_t exec(int room, int index, int type);

        /// The thread that runs trigger index of room, or null.
        /// @address 0x57F840
        EV_CONTEXT* running(int room, int index);

        /// Trigger index of room's record.
        /// @address 0x57FD70
        Record* getTrigInfo(int room, int index);

        uint8_t _00[0x2C];
        float mTimer;       ///< +0x2C, the TimeAttack timer's ticks (-1 stopped: cEventCmd::evCmd_TimeAttackEnd).
        uint8_t _30[0x64 - 0x30]; // +0x34 the Param slots (u16), +0x58 the room's local flags, +0x5C SubItemJp's item
        int32_t mTimerMode; ///< +0x64
        uint8_t _68[0x114 - 0x68];
        EV_CONTEXT mThreads[kThreadCount]; ///< +0x114

        /// The op table.
        /// @address 0xCD57D8
        static inline Op (&sOps)[kOpCount] = interop::ref<Op[kOpCount]>(0xCD57D8);

        /// The trigger conditions by record type (evalRoomTriggers 0x568270 calls them): cEventCheck::s_TriggerProc,
        /// the cEventCheck::trig_ functions.
        /// @address 0xD97368
        static inline Condition* const sConditions = &interop::ref<Condition>(0xD97368);

        /// The room scripts.
        /// @address 0xDCBEBC
        static inline sEventScript*& m_instance = interop::ref<sEventScript*>(0xDCBEBC);
    };
    static_assert(sizeof(EV_CONTEXT) == 0x88);
    static_assert(offsetof(EV_CONTEXT, mRoom) == 0x04);
    static_assert(offsetof(EV_CONTEXT, mResult) == 0x30);
    static_assert(offsetof(EV_CONTEXT, mTrigger) == 0x34);
    static_assert(offsetof(EV_CONTEXT, mStep) == 0x38);
    static_assert(offsetof(EV_CONTEXT, mCallPc) == 0x3C);
    static_assert(offsetof(EV_CONTEXT, mCallDepth) == 0x54);
    static_assert(offsetof(EV_CONTEXT, mCallA) == 0x58);
    static_assert(offsetof(EV_CONTEXT, mCallB) == 0x74);
    static_assert(offsetof(sEventScript::Record, mParam1) == 0x08);
    static_assert(offsetof(sEventScript::Record, mSubject) == 0x0C);
    static_assert(sizeof(sEventScript::Op) == 12);
    static_assert(offsetof(sEventScript, mTimer) == 0x2C);
    static_assert(offsetof(sEventScript, mTimerMode) == 0x64);
    static_assert(offsetof(sEventScript, mThreads) == 0x114);
}
