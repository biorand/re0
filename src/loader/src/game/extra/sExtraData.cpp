// prog\game\extra\sExtraData.cpp: the path is a guess (see the header).

#include "game/extra/sExtraData.h"

namespace game::extra
{
    void sExtraData::onGameSaved() { interop::call<0x586E50, &sExtraData::onGameSaved>(this); }
}
