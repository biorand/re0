#pragma once

// prog\game\chara\player\think\cPlayerThink.cpp

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    class uPlayerBase;

    /// A player's think: the controlled player's (vtable 0xCCBBE8, 0xD0 bytes) reads the controls, the partner's
    /// is a cPlayerSubThink (vtable 0xCC99B8), the AI. Both have the state below (see the Co-op wiki page).
    /// @address vtable 0xCCBBE8
    class cPlayerThink
    {
    public:
        /// The think's action (mSub). Enemies ask it of their target's think (a zombie: is the player held in a
        /// grab, sub 6?). The linker merged it with other "+0xC" getters (the list names it
        /// MtMemoryStream::getLength); the Switch build has it as getAction (+0x14 there, with 8-byte pointers).
        /// @address 0x4F9BE0
        int getAction();
        static constexpr uintptr_t kGetAction = 0x4F9BE0;

        /// The think's status (mState); the function is a shared "+8" getter that other classes use too (the list
        /// names it MtClipboardStream::getPosition). Enemies ask it of their target's think (a Hunter's follow-up
        /// blow wants the player in a damage state, a Lurker swallows only a player not in one).
        /// @address 0x8FBD10
        int getStatus();
        static constexpr uintptr_t kGetStatus = 0x8FBD10;

        /// Changes the think's routine (status): 0 idle, 1 weapon (action 5 fire, 6 reload), 2 damage, 3 dying.
        /// @address 0x4FB2A0
        void setRoutine(int state, int sub, int step);

        /// The controlled player's think (vtable +0x14): the controls. cPlayerSubThink has its own.
        /// @address 0x5077E0
        void updatePad(uPlayerBase* unit);

        /// Whether its player struggles this frame (in a grab or a pin; "rever" is the original's spelling of lever). The controlled player's think asks the
        /// controls (0x4FAC20: a struggle button pressed); the AI's rolls by HP (0x4F56C0). What
        /// uEnemyBase::enemyLeverCheck asks of the controlled player.
        /// @address vtable +0x34
        bool reverCheck() { return interop::vcall<0x34, &cPlayerThink::reverCheck>(this); }

        uint8_t _00[0x04];
        uPlayerBase* mpOwner; ///< +0x04, the unit it thinks for.
        int32_t mState; ///< +0x08
        int32_t mSub;   ///< +0x0C
        int32_t mStep;  ///< +0x10
    };
    static_assert(offsetof(cPlayerThink, mpOwner) == 0x04);
    static_assert(offsetof(cPlayerThink, mState) == 0x08);
    static_assert(offsetof(cPlayerThink, mSub) == 0x0C);
    static_assert(offsetof(cPlayerThink, mStep) == 0x10);
}
