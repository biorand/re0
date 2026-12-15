// Our name (see sGameOver.h).

#include "game/system/sGameOver.h"

namespace game
{
    void sGameOver::start(uCharaBase* unit, int cause) { interop::call<0x5ADCA0, &sGameOver::start>(this, unit, cause); }
}
