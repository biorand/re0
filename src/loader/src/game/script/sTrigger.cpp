// The room scripts' manager (see sTrigger.h).

#include "game/script/sTrigger.h"

namespace game
{
    int sTrigger::opCheckBgChange(Thread* thread) { return interop::call<0x569270, &sTrigger::opCheckBgChange>(thread); }

    int sTrigger::opTimeAttackEnd(Thread* thread) { return interop::call<0x56AC60, &sTrigger::opTimeAttackEnd>(thread); }

    int sTrigger::opSubDelete(Thread* thread) { return interop::call<0x56FDD0, &sTrigger::opSubDelete>(thread); }

    int sTrigger::opSetEnemyFlag(Thread* thread) { return interop::call<0x577970, &sTrigger::opSetEnemyFlag>(thread); }

    int sTrigger::argSize(const char* signature) { return interop::call<0x57CC10, &sTrigger::argSize>(signature); }

    void sTrigger::readArgs(Thread* thread, void* a, void* b) { interop::call<0x57CCC0, &sTrigger::readArgs>(thread, a, b); }

    uint32_t sTrigger::start(int room, int index, int type) { return interop::call<0x57F800, &sTrigger::start>(this, room, index, type); }

    sTrigger::Thread* sTrigger::running(int room, int index) { return interop::call<0x57F840, &sTrigger::running>(this, room, index); }

    sTrigger::Record* sTrigger::record(int room, int index) { return interop::call<0x57FD70, &sTrigger::record>(this, room, index); }
}
