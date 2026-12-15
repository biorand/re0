// The room scripts' ops (see cEventCmd.h).

#include "game/event/cEventCmd.h"

namespace game::script
{
    int cEventCmd::evCmd_CheckBgChange(EV_CONTEXT* thread) { return interop::call<0x569270, &cEventCmd::evCmd_CheckBgChange>(thread); }

    int cEventCmd::evCmd_TimeAttackEnd(EV_CONTEXT* thread) { return interop::call<0x56AC60, &cEventCmd::evCmd_TimeAttackEnd>(thread); }

    int cEventCmd::evCmd_SubDelete(EV_CONTEXT* thread) { return interop::call<0x56FDD0, &cEventCmd::evCmd_SubDelete>(thread); }

    int cEventCmd::evCmd_SetEnemyFlag(EV_CONTEXT* thread) { return interop::call<0x577970, &cEventCmd::evCmd_SetEnemyFlag>(thread); }

    int cEventCmd::argSize(const char* signature) { return interop::call<0x57CC10, &cEventCmd::argSize>(signature); }

    void cEventCmd::argLoad(EV_CONTEXT* thread, void* a, void* b) { interop::call<0x57CCC0, &cEventCmd::argLoad>(thread, a, b); }
}
