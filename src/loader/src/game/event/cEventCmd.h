#pragma once

// prog\game\event\cEventCmd.cpp
// The room scripts' ops (sEventScript::sOps holds them): each handler returns 0 to yield, 1 for the next op.

#include "game/script/sEventScript.h"

namespace game::script
{
    class cEventCmd
    {
    public:
        /// CheckBgChange (op 0x7D): 1 when the room's variant is in place. A null thread runs it outside a script.
        /// @address 0x569270
        static int evCmd_CheckBgChange(EV_CONTEXT* thread);

        /// TimeAttackEnd (op 0x91): stops the timer (sEventScript::mTimer = -1). A null thread doesn't advance.
        /// @address 0x56AC60
        static int evCmd_TimeAttackEnd(EV_CONTEXT* thread);

        /// SubDelete (the ch03 cable car): takes the partner out of its scene, moves its arrange node to pl0f and
        /// deletes it. A null thread runs it outside a script.
        /// @address 0x56FDD0
        static int evCmd_SubDelete(EV_CONTEXT* thread);

        /// SetEnemyFlag (op 0x27): loads the flag's enemy resources, then sets it (sFlagManager::setEnemyAsync).
        /// @address 0x577970
        static int evCmd_SetEnemyFlag(EV_CONTEXT* thread);

        /// The bytes of an op's arguments, by its signature (our name).
        /// @address 0x57CC10
        static int argSize(const char* signature);

        /// Reads the current op's arguments into a and b, by its signature.
        /// @address 0x57CCC0
        static void argLoad(EV_CONTEXT* thread, void* a, void* b);
    };
}
